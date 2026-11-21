#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <thread>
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

/// Lowers the calling thread's scheduling priority below normal, so its work yields to the frames
/// and the UI; for Late work to the lowest, so it yields to the rest of an import too
void lowerThisThreadsPriority(Urgency urgency = Urgency::Normal);

/// How long a Late helper waits for a late slot before it looks again whether any work is left:
/// short, as its parallelFor joins it once there is none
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
}  // namespace detail

/// Runs `job(i)` for every i below `count` on up to `threads` threads, the calling one among them,
/// and returns when all have run. Which thread runs which i, and in what order, is unspecified. The
/// threads it starts run below normal priority (lowerThisThreadsPriority); for Late work, each job
/// in a late slot, while the calling thread works throughout.
template <typename Job>
void parallelFor(size_t count, size_t threads, Job&& job, Urgency urgency = Urgency::Normal) {
  std::atomic<size_t> next{0};
  auto                work = [&] {
    for(size_t i = next.fetch_add(1, std::memory_order_relaxed); i < count; i = next.fetch_add(1, std::memory_order_relaxed))
      job(i);
  };
  const size_t              used = std::max<size_t>(std::min(threads, count), 1);
  std::vector<std::jthread> helpers;
  helpers.reserve(used - 1);
  for(size_t t = 1; t < used; ++t)
    helpers.emplace_back([&] {
      lowerThisThreadsPriority(urgency);
      if(urgency == Urgency::Normal)
        return work();
      while(next.load(std::memory_order_relaxed) < count)
        if(detail::takeLateSlot(kLateSlotWait)) {
          if(const size_t i = next.fetch_add(1, std::memory_order_relaxed); i < count)
            job(i);
          detail::releaseLateSlot();
        }
    });
  work();
}  // the helpers join here

}  // namespace fv::core
