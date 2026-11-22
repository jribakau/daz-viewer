#pragma once

#include "engine/core/parallel.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>

namespace fv::world {

/// While one lives, parallelFor runs on the calling thread alone (a test that a bake is the same however
/// many threads make it); process-wide
class Serial {
public:
  Serial() { ++count(); }
  ~Serial() { --count(); }
  Serial(const Serial&)            = delete;
  Serial& operator=(const Serial&) = delete;
  /// Whether one lives
  static bool on() { return count().load() > 0; }

private:
  static std::atomic<int>& count() {
    static std::atomic<int> serials{0};
    return serials;
  }
};

/// Runs `job(begin, end)` over [0, count) a range of `grain` at a time on core::parallelFor's threads
/// (the background ones: an import's, a planet's bake): the planet's loops are written over ranges, a
/// range's work small and alike, so they are handed out a range at a time, not an index
template <typename Job>
void parallelFor(size_t count, size_t grain, Job&& job) {
  if(count == 0)
    return;
  const size_t step   = std::max<size_t>(grain, 1);
  const size_t ranges = (count + step - 1) / step;
  core::parallelFor(ranges, Serial::on() ? 1 : core::backgroundThreads(), [&](size_t range) {
    const size_t begin = range * step;
    job(begin, std::min(count, begin + step));
  });
}

}  // namespace fv::world
