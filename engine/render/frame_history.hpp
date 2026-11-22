#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace fv::render {

/// The last frames' times, for the stats overlay's graph: each presented frame's start to the next's
/// (what the loop takes, waits and pacing included) and the GPU's time the profiler last read back
/// then (a few frames late). The render thread adds; any thread reads what came after what it had
/// (the old renderer's /frametimes?since=).
class FrameHistory {
public:
  /// Frames kept: the graph's width, a pixel a frame (the old app's GRAPH_FRAMES)
  static constexpr size_t kKept = 240;

  /// The frames after `since` (a count of frames added), oldest first, ms each; `next` is the count now
  struct Recent {
    uint64_t            next = 0;
    std::vector<double> interval;
    std::vector<double> gpu;
  };

  /// Keeps a frame presented `intervalMs` after the one before, its GPU work `gpuMs`, over the oldest
  /// once kKept are kept; any thread
  void add(double intervalMs, double gpuMs) {
    std::lock_guard lock(m_mutex);
    m_frames[size_t(m_count % kKept)] = {intervalMs, gpuMs};
    ++m_count;
  }

  /// What came after `since`; the last kKept at most, all of them when `since` is past the count (a
  /// history begun again)
  Recent since(uint64_t since) const {
    std::lock_guard lock(m_mutex);
    Recent          out{.next = m_count};
    if(since > m_count)
      since = 0;
    const uint64_t first = std::max(since, m_count > kKept ? m_count - kKept : 0);
    for(uint64_t f = first; f < m_count; ++f) {
      out.interval.push_back(m_frames[size_t(f % kKept)].interval);
      out.gpu.push_back(m_frames[size_t(f % kKept)].gpu);
    }
    return out;
  }

private:
  struct Frame {
    double interval = 0.0;
    double gpu      = 0.0;
  };
  mutable std::mutex m_mutex;
  std::vector<Frame> m_frames = std::vector<Frame>(kKept);
  uint64_t           m_count  = 0;
};

}  // namespace fv::render
