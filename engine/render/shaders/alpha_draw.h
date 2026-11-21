// The arithmetic of the path tracer's alpha tests (path_trace.slang), after the old renderer's
// pathtrace_functions.h.slang: the draw a DLSS frame takes from a hash of the place on the triangle,
// and the roulette a shadow ray plays through layers of alpha. Read by the path tracer and by C++
// (render/tests).
#ifndef FV_ALPHA_DRAW_H
#define FV_ALPHA_DRAW_H

#ifdef __cplusplus
#include <cstdint>
namespace fv::render::shaderio {
#endif

/// Cells a triangle's two barycentric axes are each cut into for a DLSS frame's alpha test (the old
/// renderer's ALPHA_HASH_BINS): a cell's decision holds while the frame's jitter moves the ray within
/// it. Finer cells flicker under the jitter; coarser ones clump a soft edge.
static const uint32_t kAlphaHashCells = 64;
/// The bits of a hash a draw is made of, its top ones: as many as a float holds exactly, so a draw
/// never rounds up to 1 (and a surface of opacity 1 is always kept)
static const uint32_t kAlphaDrawBits = 24;
static const uint32_t kHashBits      = 32;
/// Below this a shadow ray's share of the light through layers of alpha is rouletted rather than
/// carried on (the old renderer's SHADOW_ROULETTE_BELOW): through many faint layers it stays unbiased
static const float kShadowRouletteBelow = 0.05F;

/// The cell of kAlphaHashCells by kAlphaHashCells that barycentrics `bx` and `by` (the triangle's
/// second and third corners') fall in
inline uint32_t alphaCell(float bx, float by) {
  const float    cells = float(kAlphaHashCells);
  const uint32_t x     = bx > 0.0F ? uint32_t(bx * cells) : 0u;
  const uint32_t y     = by > 0.0F ? uint32_t(by * cells) : 0u;
  return (x < kAlphaHashCells ? x : kAlphaHashCells - 1) * kAlphaHashCells + (y < kAlphaHashCells ? y : kAlphaHashCells - 1);
}

/// A hash as an alpha test's draw, in [0, 1): its top kAlphaDrawBits bits, exactly
inline float alphaDrawOf(uint32_t hash) {
  return float(hash >> (kHashBits - kAlphaDrawBits)) / float(1u << kAlphaDrawBits);
}

/// A shadow ray's share of the light `through` layers of alpha, rouletted by `u` in [0, 1): as it is
/// from kShadowRouletteBelow up; below, kShadowRouletteBelow with the chance through /
/// kShadowRouletteBelow and 0 otherwise, which averages to it
inline float shadowRoulette(float through, float u) {
  if(through >= kShadowRouletteBelow)
    return through;
  return through > 0.0F && u * kShadowRouletteBelow < through ? kShadowRouletteBelow : 0.0F;
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
