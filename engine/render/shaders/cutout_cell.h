// A far cut-out read a cell of its texels at a time on a DLSS frame (the old renderer's
// cutout_cell.h.slang, its Steady far leaves): which of a MASK map's texels a hit reads. One ray a
// pixel reads one texel of the many a far leaf card puts in the pixel, and the frame's sub-pixel
// jitter picks another each frame, so a leaf thinner than the pixel is in one frame and out the
// next, and the network can't settle it. A cell's one texel holds while the jitter moves inside it,
// and the card keeps the share of it that is solid, where a cut-off on a mip's average would thin a
// leafy card away. Read by the path tracer and by C++ (render/tests).
#ifndef FV_CUTOUT_CELL_H
#define FV_CUTOUT_CELL_H

#include "alpha_draw.h"

#ifdef __cplusplus
#include <glm/glm.hpp>
namespace fv::render::shaderio {
using float2 = glm::vec2;
using glm::exp2;
using glm::floor;
using glm::log2;
#endif

/// Chris Wellons's lowbias32, an integer hash whose every input bit moves every output bit (its
/// constants are his search's)
inline uint32_t lowbias32(uint32_t x) {
  x ^= x >> 16u;
  x *= 0x7feb352du;
  x ^= x >> 15u;
  x *= 0x846ca68bu;
  x ^= x >> 16u;
  return x;
}

/// A cell's hash: its place among the cells of its size, and the size (its log2), as the old
/// renderer hashes it
inline uint32_t cutoutCellHash(int32_t x, int32_t y, int32_t level) {
  return lowbias32(lowbias32(lowbias32(uint32_t(x)) ^ uint32_t(y)) ^ uint32_t(level));
}

/// The texel a hit at `texel` (in the map's texels, fractional) reads, its centre, for a ray whose
/// footprint there covers `texels` of them across. Under one, where it falls. Wider, the map is taken
/// a square cell at a time, a power of two across: the one at or under the footprint, or the one past
/// it, which of the two by a hash of the wider cell against how far between them the footprint is,
/// so a card goes from one to the next a cell at a time as it nears or recedes. A cell reads one of
/// its texels: one of its four quarters picked by its hash, then a quarter of that, down to a texel.
/// So every texel of a map is as likely to stand for its cell (a pattern repeating every few texels
/// keeps its share, never a power of two's alias of it), and a cell reads what one of its quarters
/// does: the cells that give way to a wider one change a quarter at a time, never all at once.
inline float2 cutoutCellTexel(float2 texel, float texels) {
  if(!(texels >= 1.0F))  // (a NaN too)
    return texel;
  const float   x     = log2(texels);
  const float   wider = floor(x) + 1.0F;
  const float   span  = exp2(wider);
  const int32_t bx    = int32_t(floor(texel.x / span));
  const int32_t by    = int32_t(floor(texel.y / span));
  const float   h     = alphaDrawOf(cutoutCellHash(bx, by, int32_t(wider)));
  int32_t       level = h < x - floor(x) ? int32_t(wider) : int32_t(wider) - 1;
  const float   cell  = exp2(float(level));
  int32_t       ax    = int32_t(floor(texel.x / cell));
  int32_t       ay    = int32_t(floor(texel.y / cell));
  for(; level > 0; level--) {
    const uint32_t q = cutoutCellHash(ax, ay, level);
    ax               = ax * 2 + int32_t(q & 1u);
    ay               = ay * 2 + int32_t((q >> 1u) & 1u);
  }
  return float2(float(ax) + 0.5F, float(ay) + 0.5F);
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
