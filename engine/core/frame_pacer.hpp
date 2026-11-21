#pragma once

#include <chrono>
#include <cstdint>

namespace fv::core {

/// Holds a frame loop to at most a set number of frames a second (Rogue's FramePacer).
///
/// Frames start on a grid a period apart, so the rate holds however long each frame's own work takes:
/// a frame that is done early waits for its slot. One that comes late starts at once, and the grid
/// starts again from it; the frames after it don't hurry to catch up.
class FramePacer {
public:
  using Clock = std::chrono::steady_clock;

  /// The lowest limit it takes, frames a second: a frame slower than this is too slow to steer by
  static constexpr uint32_t kMinLimit = 10;
  /// The highest: past it a limit no longer saves anything worth having
  static constexpr uint32_t kMaxLimit = 1000;

  FramePacer();
  ~FramePacer();
  FramePacer(const FramePacer&)            = delete;
  FramePacer& operator=(const FramePacer&) = delete;

  /// Limits frames to `fps` a second, within [kMinLimit, kMaxLimit]; 0 for no limit
  void setLimit(uint32_t fps);
  /// Frames a second at most; 0: no limit
  uint32_t limit() const { return m_limit; }

  /// When the frame asking at `now` may start: `now` without a limit or when it is late, otherwise
  /// its slot on the grid. The next frame's slot is a period after the time returned.
  Clock::time_point nextStart(Clock::time_point now);
  /// Waits until `when`, to within a fraction of a millisecond (on Windows a high-resolution timer:
  /// a plain sleep can overshoot by a whole timer tick, up to 15.6 ms)
  void waitUntil(Clock::time_point when);

private:
  uint32_t                 m_limit = 0;
  std::chrono::nanoseconds m_period{0};
  Clock::time_point        m_lastStart{};  // the last frame's slot
#ifdef _WIN32
  void* m_timer = nullptr;  // the high-resolution waitable timer; none before Windows 10 1803
#endif
};

}  // namespace fv::core
