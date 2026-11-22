#pragma once

#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <utility>

namespace fv::core {

/// Calls what it was last given once a while has passed with nothing else given meanwhile (a debounce):
/// what is done when something has stood still. The call is on a thread of its own, so it hands any
/// work on (a worker's, the UI thread's) and returns.
class Later {
public:
  using Clock = std::chrono::steady_clock;

  Later()
      : m_thread([this](std::stop_token stop) { run(stop); }) {}
  Later(const Later&)            = delete;
  Later& operator=(const Later&) = delete;
  ~Later() { stop(); }

  /// Calls `job` `delay` from now, unless another is given first: the one given before is dropped
  void after(Clock::duration delay, std::function<void()> job) {
    {
      std::lock_guard lock(m_mutex);
      m_due = Clock::now() + delay;
      m_job = std::move(job);
    }
    m_wake.notify_all();
  }
  /// Drops what is waiting, uncalled
  void cancel() {
    {
      std::lock_guard lock(m_mutex);
      m_due.reset();
      m_job = nullptr;
    }
    m_wake.notify_all();
  }
  /// Drops what is waiting and joins the thread: once a call under way has returned
  void stop() {
    cancel();
    if(m_thread.joinable()) {
      m_thread.request_stop();
      m_thread.join();
    }
  }

private:
  void run(std::stop_token stop) {
    std::unique_lock lock(m_mutex);
    while(!stop.stop_requested()) {
      if(!m_due) {
        m_wake.wait(lock, stop, [this] { return m_due.has_value(); });
        continue;
      }
      // until it is due, unless it is put off or dropped meanwhile
      const Clock::time_point due = *m_due;
      if(m_wake.wait_until(lock, stop, due, [this, due] { return m_due != due; }) || stop.stop_requested())
        continue;
      std::function<void()> job = std::exchange(m_job, nullptr);
      m_due.reset();
      lock.unlock();
      if(job)
        job();
      lock.lock();
    }
  }

  std::mutex                       m_mutex;
  std::condition_variable_any      m_wake;
  std::optional<Clock::time_point> m_due;
  std::function<void()>            m_job;
  std::jthread                     m_thread;  // last: it reads the rest
};

}  // namespace fv::core
