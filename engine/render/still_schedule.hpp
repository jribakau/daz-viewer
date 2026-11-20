#pragma once

#include <algorithm>
#include <cstdint>

namespace fv::render {

/// When the still's denoiser runs (the old renderer's AutoDenoiseSchedule): each time the still's light
/// reaches the next multiple of `interval` samples a pixel, and on its final image. Counted in samples,
/// not frames, so a frame of several samples lands where a frame of one would.
///
/// After the moving view's network (a hand-off ending at `handoffEnd` samples), the first denoises
/// come sooner: each time the samples double from kHandoffFirst, and at the hand-off's end. Each
/// doubling halves the noise's variance, so each is a visible step. From there the step grows with the
/// samples, max(interval, last / 4), as the noise falls as one over their root and each denoise costs
/// GPU time; one within a step of the cap is left to the final image. A 128-sample still after a
/// 32-sample hand-off denoises at 4, 8, 16, 32, 40, 50, 62, 77, 96 and 128.
class StillSchedule {
public:
  /// The samples a pixel has at a hand-off's first denoise
  static constexpr uint32_t kHandoffFirst = 4;
  /// After the hand-off, the step to the next denoise is at least one over this of the samples: the
  /// noise falls as one over their root, so a fixed step would denoise ever more often for ever less
  static constexpr uint32_t kStepShare = 4;

  /// Whether the image of `samples` a pixel is due: it reached a multiple of `interval` the last
  /// denoise hadn't, or it is the final image (`final`); fewer samples than the last denoise's are a
  /// still that started over. Before `handoffEnd` (0: no hand-off), when the
  /// samples doubled since the last denoise or reached `handoffEnd`; after it, when they grew by
  /// max(interval, last / 4) and are more than a step short of `maxSamples` (0: no cap known).
  bool isDue(uint32_t samples, uint32_t interval, bool final = false, uint32_t handoffEnd = 0, uint32_t maxSamples = 0) {
    if(samples < m_last)  // the still started over
      m_last = 0;
    if(samples == 0)
      return false;
    if(final)
      return true;
    if(m_last < handoffEnd)
      return samples >= std::min(std::max(2 * m_last, kHandoffFirst), handoffEnd);
    if(interval == 0)
      return false;
    if(handoffEnd == 0)
      return samples / interval > m_last / interval;
    if(samples < m_last + std::max(interval, m_last / kStepShare))
      return false;
    return maxSamples == 0 || (maxSamples > samples && maxSamples - samples >= std::max(interval, samples / kStepShare));
  }

  /// The image of `samples` was denoised (or tried: a failure isn't tried again each frame)
  void markDenoised(uint32_t samples) { m_last = samples; }
  /// No denoise so far holds (a new network): the next due one is the first
  void forget() { m_last = 0; }

private:
  uint32_t m_last = 0;  // the samples a pixel had at the last denoise
};

}  // namespace fv::render
