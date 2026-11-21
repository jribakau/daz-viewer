#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <vector>

namespace fv::core {

/// Threads a background job like an import may take: all but two of the machine's, so the render
/// thread and the display's compositor keep a core each. An import on every core made the viewport's
/// frames wait 15-55 ms on the compositor while a 2 GB scene loaded (16 threads, RTX 4080).
inline size_t backgroundThreads() {
  constexpr size_t kLeftFree = 2;
  const size_t     hardware  = std::max<size_t>(std::thread::hardware_concurrency(), 1);
  return hardware > kLeftFree ? hardware - kLeftFree : 1;
}

/// How soon what a parallelFor does is waited for
enum class Urgency : uint8_t {
  Normal,  ///< by the next step of the work it is part of (a figure's morphs, before it is fitted)
  Late,    ///< by nothing but the work's end (an import's images): its helpers run at the lowest
           ///< priority, a job at a time in a late slot (detail::takeLateSlot)
};

/// Has each of the pool's threads call `release` whenever it runs out of work: to give back what a
/// thread keeps from one job to its next (a decoder's scratch, io::releaseDecodeScratch), which a
/// pool thread, living on, would otherwise hold for good. A function registered twice is called once.
void releaseWhenIdle(void (*release)());

/// Lowers the calling thread's scheduling priority below normal, so its work yields to the frames
/// and the UI; for Late work to the lowest, so it yields to the rest of an import too
void lowerThisThreadsPriority(Urgency urgency = Urgency::Normal);

/// How long a Late helper waits for a late slot before it looks again whether any work is left:
/// short, as its parallelFor waits for it once there is none
constexpr std::chrono::milliseconds kLateSlotWait{5};

namespace detail {
/// Takes one of the process's late slots, backgroundThreads() of them, which every Late parallelFor's
/// helpers share, a job each: however many imports decode their images beside each other, no more
/// than that many are decoded at once (a thread each, a scene's 260 were, and took 20 GB). Waits up
/// to `wait` for one.
/// @return whether it was taken, to be given back by releaseLateSlot()
bool takeLateSlot(std::chrono::milliseconds wait);
/// Gives back a slot takeLateSlot() took
void releaseLateSlot();

/// One parallelFor's work, shared with the pool's threads that help with it: its indices, handed out
/// one at a time, and its job, which a helper runs only if it joined before the call closed it (the
/// job lives on the caller's stack). A pool thread that comes to it later leaves it untouched.
struct Batch {
  size_t  count                          = 0;
  Urgency urgency                        = Urgency::Normal;
  void (*run)(const void* job, size_t i) = nullptr;
  const void*             job            = nullptr;
  std::atomic<size_t>     next{0};
  std::atomic<bool>       closed{false};  ///< the caller is done with it: no helper may join now
  std::atomic<bool>       failed{false};  ///< a job threw: no more are started
  std::atomic<uint32_t>   helping{0};     ///< the pool's threads inside it now
  std::exception_ptr      error;          ///< what the first job to throw threw
  std::mutex              mutex;          ///< with `left`: the caller waits for the helpers to leave
  std::condition_variable left;
};

/// Runs `batch`'s jobs on this thread until none are left or one has thrown; as a pool thread
/// helping (`helper`), a Late batch's a job at a time in a late slot
void work(Batch& batch, bool helper);
/// Offers `batch` to up to `helpers` of the process's pool's threads (backgroundThreads() of them,
/// started once, below normal priority), which run it as they come free
void offer(const std::shared_ptr<Batch>& batch, size_t helpers);
/// Closes `batch` and waits for the pool's threads inside it to leave
void finish(Batch& batch);
}  // namespace detail

/// Runs `job(i)` for every i below `count` on up to `threads` threads, the calling one among them,
/// and returns when all have run. Which thread runs which i, and in what order, is unspecified. The
/// others are the process's pool's (detail::offer), shared by every parallelFor, so one inside
/// another's job takes no threads beyond them; they run below normal priority, for Late work at the
/// lowest and each job in a late slot, while the calling thread works throughout. A job that throws
/// stops the rest from starting, and the first exception is thrown here once the others have left.
template <typename Job>
void parallelFor(size_t count, size_t threads, Job&& job, Urgency urgency = Urgency::Normal) {
  if(count == 0)
    return;
  using Callable   = std::remove_reference_t<Job>;
  const auto batch = std::make_shared<detail::Batch>();
  batch->count     = count;
  batch->urgency   = urgency;
  batch->job       = std::addressof(job);
  batch->run       = [](const void* j, size_t i) { (*static_cast<Callable*>(const_cast<void*>(j)))(i); };
  if(const size_t used = std::max<size_t>(std::min(threads, count), 1); used > 1)
    detail::offer(batch, used - 1);
  detail::work(*batch, false);
  detail::finish(*batch);
  if(batch->error)
    std::rethrow_exception(batch->error);
}

}  // namespace fv::core
