#include "engine/core/parallel.hpp"

#include <windows.h>

#include <deque>
#include <semaphore>
#include <stop_token>

namespace fv::core {

namespace {
// What the pool's threads call as they run out of work (releaseWhenIdle)
std::mutex              g_releasesMutex;
std::vector<void (*)()> g_releases;

void releaseIdle() {
  std::vector<void (*)()> releases;
  {
    std::lock_guard lock(g_releasesMutex);
    releases = g_releases;
  }
  for(void (*release)() : releases)
    release();
}

std::counting_semaphore<>& lateSlots() {
  static std::counting_semaphore<> slots{std::ptrdiff_t(backgroundThreads())};
  return slots;
}

// The threads every parallelFor's helpers are, backgroundThreads() of them, started on first use
// below normal priority: each takes the batches offered, one at a time, in the order they came. A
// batch offered to more of them than come to it in time is left by the late ones untouched.
class Pool {
public:
  static Pool& get() {
    // never destroyed: its threads wait on its queue until the process ends, and a pool torn down
    // with the statics would join threads the exit may already have stopped
    static Pool* const pool = new Pool();
    return *pool;
  }

  size_t size() const { return m_threads.size(); }

  void offer(const std::shared_ptr<detail::Batch>& batch, size_t helpers) {
    {
      std::lock_guard lock(m_mutex);
      for(size_t h = 0; h < helpers; ++h)
        m_offered.push_back(batch);
    }
    if(helpers == 1)
      m_waiting.notify_one();
    else
      m_waiting.notify_all();
  }

private:
  Pool() {
    const size_t count = backgroundThreads();
    m_threads.reserve(count);
    for(size_t t = 0; t < count; ++t)
      m_threads.emplace_back([this](std::stop_token stop) { run(stop); });
  }

  void run(std::stop_token stop) {
    lowerThisThreadsPriority();
    bool worked = false;  // since it last gave back what it keeps
    for(;;) {
      std::shared_ptr<detail::Batch> batch;
      {
        std::unique_lock lock(m_mutex);
        if(worked && m_offered.empty()) {
          lock.unlock();
          releaseIdle();
          worked = false;
          lock.lock();
        }
        if(!m_waiting.wait(lock, stop, [&] { return !m_offered.empty(); }))
          return;
        batch = std::move(m_offered.front());
        m_offered.pop_front();
      }
      help(*batch);
      worked = true;
    }
  }

  // Joins `batch` if its caller hasn't closed it, works on it, and leaves it. Joining before looking
  // whether it is closed, as the caller closes it before looking whether anyone is in it, means
  // that one of the two sees the other: the job is never run once the call has returned.
  static void help(detail::Batch& batch) {
    batch.helping.fetch_add(1);
    if(!batch.closed.load()) {
      const bool late = batch.urgency == Urgency::Late;
      if(late)
        lowerThisThreadsPriority(Urgency::Late);
      detail::work(batch, true);
      if(late)
        lowerThisThreadsPriority();
    }
    if(batch.helping.fetch_sub(1) == 1) {
      std::lock_guard lock(batch.mutex);
      batch.left.notify_all();
    }
  }

  std::mutex                                 m_mutex;  // over m_offered
  std::condition_variable_any                m_waiting;
  std::deque<std::shared_ptr<detail::Batch>> m_offered;
  std::vector<std::jthread>                  m_threads;  // last: they read the rest from their start
};

// Runs `batch`'s job `i`, the first exception any of its jobs throws kept and the rest stopped
void runOne(detail::Batch& batch, size_t i) {
  try {
    batch.run(batch.job, i);
  } catch(...) {
    if(!batch.failed.exchange(true))
      batch.error = std::current_exception();
  }
}
}  // namespace

void releaseWhenIdle(void (*release)()) {
  std::lock_guard lock(g_releasesMutex);
  if(std::ranges::find(g_releases, release) == g_releases.end())
    g_releases.push_back(release);
}

void lowerThisThreadsPriority(Urgency urgency) {
  SetThreadPriority(GetCurrentThread(), urgency == Urgency::Late ? THREAD_PRIORITY_LOWEST : THREAD_PRIORITY_BELOW_NORMAL);
}

namespace detail {
bool takeLateSlot(std::chrono::milliseconds wait) {
  return lateSlots().try_acquire_for(wait);
}

void releaseLateSlot() {
  lateSlots().release();
}

void work(Batch& batch, bool helper) {
  const auto more = [&] { return !batch.failed.load(std::memory_order_relaxed); };
  if(!helper || batch.urgency == Urgency::Normal) {
    for(size_t i = batch.next.fetch_add(1, std::memory_order_relaxed); i < batch.count && more();
        i        = batch.next.fetch_add(1, std::memory_order_relaxed))
      runOne(batch, i);
    return;
  }
  while(batch.next.load(std::memory_order_relaxed) < batch.count && more())
    if(takeLateSlot(kLateSlotWait)) {
      if(const size_t i = batch.next.fetch_add(1, std::memory_order_relaxed); i < batch.count && more())
        runOne(batch, i);
      releaseLateSlot();
    }
}

void offer(const std::shared_ptr<Batch>& batch, size_t helpers) {
  Pool& pool = Pool::get();
  pool.offer(batch, std::min(helpers, pool.size()));  // more than it has would come too late to help
}

void finish(Batch& batch) {
  batch.closed.store(true);
  std::unique_lock lock(batch.mutex);
  batch.left.wait(lock, [&] { return batch.helping.load() == 0; });
}
}  // namespace detail

}  // namespace fv::core
