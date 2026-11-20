// The still's Keep detail per pixel (the old renderer's still_keep.h.slang): where a pixel of the
// still's light has already converged, it is shown as it is, and the denoiser's image only where it is
// still noisy, so the denoiser can't smooth or shift what the samples have settled. Against
// 2048-sample references it never did worse than Ray Reconstruction alone, and halved a figure's error
// in daylight (the old renderer's measure). Read by still_keep.slang and by C++ (render/tests).
#ifndef FV_STILL_KEEP_H
#define FV_STILL_KEEP_H

#ifdef __cplusplus
#include <cmath>
namespace fv::render::shaderio {
using std::sqrt;
#endif

/// Below this many samples a pixel's spread is too uncertain to trust (a rare bright path not yet
/// drawn): the denoised image alone
static const int kStillKeepMinSamples = 16;
/// Where the share kept falls from all to none, as multiples of the threshold
static const float kStillKeepFrom = 0.5F;
static const float kStillKeepTo   = 1.5F;
/// The least brightness a pixel's noise is measured against, and the least exposure a threshold is
/// taken back through: a black pixel or an exposure of 0 would divide by zero
static const float kStillKeepFloor = 1e-4F;

/// A pixel's noise, squared: its mean's standard error over the root of its brightness (the old
/// renderer's adaptive stop's measure), from `second`, the mean of its samples' luminance squared,
/// `mean`, the mean luminance, and `samples`. Squared, so neighbours average as variances do;
/// negative with too few samples to tell.
inline float stillKeepNoise(float second, float mean, int samples) {
  if(samples < kStillKeepMinSamples)
    return -1.0F;
  const float spread   = second - mean * mean;
  const float variance = (spread > 0.0F ? spread : 0.0F) * float(samples) / float(samples - 1);
  return variance / float(samples) / (mean > kStillKeepFloor ? mean : kStillKeepFloor);
}

/// The share of its own light a pixel keeps over the denoised image, from its noise squared
/// (stillKeepNoise, averaged over the pixel and its neighbours) against `threshold`: all at half the
/// threshold or less, none at one and a half times it or more; none with too few samples or the
/// threshold 0 (off)
inline float stillKeepShare(float noiseSquared, float threshold) {
  if(threshold <= 0.0F || noiseSquared < 0.0F)
    return 0.0F;
  const float noise = sqrt(noiseSquared);
  const float t     = (kStillKeepTo * threshold - noise) / ((kStillKeepTo - kStillKeepFrom) * threshold);
  return t < 0.0F ? 0.0F : (t > 1.0F ? 1.0F : t);
}

/// The threshold in the scene's light for `noise` in displayed brightness, the light developed through
/// `exposure`: a dark scene brought up by it converges to the same visible noise
inline float stillKeepThreshold(float noise, float exposure) {
  return noise / sqrt(exposure > kStillKeepFloor ? exposure : kStillKeepFloor);
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
