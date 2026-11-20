#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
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

/// Lowers the calling thread's scheduling priority below normal, so its work yields to the frames
/// and the UI
void lowerThisThreadsPriority();

/// Runs `job(i)` for every i below `count` on up to `threads` threads, the calling one among them,
/// and returns when all have run. Which thread runs which i, and in what order, is unspecified; the
/// threads it starts run below normal priority (lowerThisThreadsPriority).
template <typename Job>
void parallelFor(size_t count, size_t threads, Job&& job) {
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
      lowerThisThreadsPriority();
      work();
    });
  work();
}  // the helpers join here

}  // namespace fv::core
