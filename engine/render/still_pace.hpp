#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace fv::render {

/// How many samples of the still a frame traces: as many as fit a share of the display's frame, so the
/// still converges as fast as the GPU allows while the frames still come at the display's rate, and the
/// frame a drag starts on waits no longer behind them (the old renderer's Auto SPP, its frame-rate
/// targets, against the display's frame rather than a fixed rate). A frame's samples are dispatches of
/// one sample each, which cost what one a frame does; the old renderer looped them in its shader, at a
/// fifth more each (the old app's ptSamples), and so traced one a frame.
///
/// The display's frame is the mean of the last frames' gaps, but for the longest and the shortest. One
/// gap alone says little: the CPU records a frame ahead of the GPU, so one gap is quick and the next
/// two refreshes long (1.2 and 7.2 ms at 240 Hz), and a hitch is followed by quick frames catching up.
/// With vsync the mean is the display's refresh while the frames fit in it, and the frames' own length
/// while they don't, which the next ones then trace a share of, fewer, until they fit. Without vsync
/// the gaps are the frames' own, and the samples fall to one or two a frame: the GPU is as busy.
class StillPace {
public:
  /// The share of the display's frame a frame's samples may take: the rest is the develop pass and the
  /// copy to the window, a few tenths of a ms. A frame that runs over (one with a denoise) is shown a
  /// refresh late; at 1 or more, frames too long for the display would never trace fewer.
  static constexpr double kFrameShare = 0.9;
  /// The frames whose gaps the display's frame is the mean of: a tenth of a second at 240 Hz. A
  /// multiple of two and of three, so a rhythm of either falls whole into it.
  static constexpr size_t kGapFrames = 24;
  /// The most samples a frame traces: each is a dispatch and a barrier to record, and a view whose
  /// samples are this quick has the still's 500 in eight frames anyway
  static constexpr uint32_t kMaxFrameSamples = 64;

  /// A frame began `ms` after the one before it
  void frameBegan(double ms) {
    m_gaps[m_next] = ms;
    m_next         = (m_next + 1) % kGapFrames;
    m_count        = std::min(m_count + 1, kGapFrames);
  }

  /// The display's frame as the last frames show it, ms; 0 before two frames
  double frameMs() const {
    if(m_count == 0)
      return 0.0;
    double sum = 0.0, longest = 0.0, shortest = std::numeric_limits<double>::max();
    for(size_t i = 0; i < m_count; ++i) {  // the first m_count are the frames' while it fills
      sum += m_gaps[i];
      longest  = std::max(longest, m_gaps[i]);
      shortest = std::min(shortest, m_gaps[i]);
    }
    return m_count < 3 ? sum / double(m_count) : (sum - longest - shortest) / double(m_count - 2);
  }

  /// The samples the next frame of a still traces, up to the `remaining` of it, at `sampleMs` a sample
  /// as the GPU timed this still's (0: none read back yet, and one a frame until then: the last still's
  /// may be of another view, at another cost)
  uint32_t samples(double sampleMs, uint32_t remaining) const {
    const uint32_t most  = std::min(remaining, kMaxFrameSamples);
    const double   frame = frameMs();
    if(most == 0 || !(sampleMs > 0.0) || !(frame > 0.0))
      return std::min(most, 1u);
    return uint32_t(std::clamp(kFrameShare * frame / sampleMs, 1.0, double(most)));
  }

private:
  std::array<double, kGapFrames> m_gaps{};
  size_t                         m_next  = 0;  // the gap frameBegan writes next
  size_t                         m_count = 0;  // gaps written, up to kGapFrames
};

}  // namespace fv::render
