// Bloom's kernels (the old renderer's bloom.h.slang): a lens's glow round bright light, and a star
// across the aperture's blades, made of the frame's light without making or losing any. The glow is a
// pyramid of blurred copies, each half the size of the one before (bloomDownOffset: Jimenez's 13
// bilinear taps, weights summing to 1), summed back up from the coarsest with geometric weights (each
// level kBloomTail of the one before it, through the tent of bloomTentOffset), so it has a long tail;
// the develop pass moves a share of each pixel's light into it. The star: spikes across the aperture's
// straight edges, as a polygon's diffraction draws them, one line through each pair of parallel edges,
// so an even number of blades gives as many spikes and an odd number twice as many; none for a round
// aperture. Read by bloom.slang, the develop pass's shaders and C++ (render/bloom_pass.*, render/tests).
#ifndef FV_BLOOM_H
#define FV_BLOOM_H

#include "aperture.h"  // kApertureTurn, kFewestBlades: the star's lines cross sampleAperture's polygon's edges

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
namespace fv::render::shaderio {
using float2 = glm::vec2;
using std::exp;
using std::max;
using std::min;
#endif

/// The pyramid's most levels below the picture: eight halvings, a 4K picture's down to its smallest
static const int kBloomMostLevels = 8;
/// A level's shorter side at least this, pixels: a smaller one holds nothing the glow's tail misses
static const int kBloomLeastSide = 8;
/// Each coarser level's weight over the finer one's as the glow is summed up: its tail. Nearer 1, a
/// haze over the frame; nearer 0, a tight halo.
static const float kBloomTail = 0.65f;
/// The level the star is drawn on: the quarter-size one, where a spike's taps are few and smooth. A
/// picture with fewer levels than this doesn't bloom.
static const int kBloomStarLevel = 2;
/// A spike's taps each way, its length as a share of the picture's height, and how fast it fades: a
/// tap's weight is exp(-kBloomStarFalloff times its share of the length)
static const int   kBloomStarTaps    = 32;
static const float kBloomStarLength  = 0.08f;
static const float kBloomStarFalloff = 4.0f;
/// The light the glow takes in, in units of the tone map's white after its exposure: enough for a lamp
/// to bloom, short of a sun's disk or a firefly's halo swamping the frame
static const float kBloomLimit = 4096.0f;
/// The downsample's taps, and the tent's that reads a coarser level
static const int kBloomDownTaps = 13;
static const int kBloomTentTaps = 9;

/// The pyramid's levels below a `width` x `height` picture: halving until the shorter side would go
/// under kBloomLeastSide, at most kBloomMostLevels
inline int bloomLevels(int width, int height) {
  int levels = 0;
  int side   = min(width, height);
  while(levels < kBloomMostLevels && side / 2 >= kBloomLeastSide) {
    side /= 2;
    levels++;
  }
  return levels;
}

/// A level's side from the picture's `side`: halved `level` times, rounded up
inline int bloomLevelSide(int side, int level) {
  return max(1, (side + (1 << level) - 1) >> level);
}

/// Tap `i` of the downsample's kBloomDownTaps, in the finer level's texels from the coarser pixel's
/// centre: each a bilinear tap, the mean of the four texels round it
inline float2 bloomDownOffset(int i) {
  if(i == 0)
    return float2(0.0f, 0.0f);
  if(i < 5)  // the inner square
    return float2((i & 1) != 0 ? -1.0f : 1.0f, (i & 2) != 0 ? -1.0f : 1.0f);
  if(i < 9) {  // the outer cross
    const int k = i - 5;
    return k < 2 ? float2(k == 0 ? -2.0f : 2.0f, 0.0f) : float2(0.0f, k == 2 ? -2.0f : 2.0f);
  }
  const int k = i - 9;  // the outer corners
  return float2((k & 1) != 0 ? -2.0f : 2.0f, (k & 2) != 0 ? -2.0f : 2.0f);
}

/// Tap `i`'s weight: the centre and the inner square an eighth each, the cross a sixteenth, the corners
/// a thirty-second
inline float bloomDownWeight(int i) {
  return i < 5 ? 0.125f : (i < 9 ? 0.0625f : 0.03125f);
}

/// Tap `i` of the tent's kBloomTentTaps that reads a coarser level, in its texels
inline float2 bloomTentOffset(int i) {
  return float2(float(i % 3 - 1), float(i / 3 - 1));
}

/// Tap `i`'s weight: 1 2 1 by 1 2 1, over 16
inline float bloomTentWeight(int i) {
  const int x = i % 3, y = i / 3;
  return float((x == 1 ? 2 : 1) * (y == 1 ? 2 : 1)) / 16.0f;
}

/// The star's lines for `blades` aperture blades: none for a round aperture, half as many as blades
/// when even (opposite edges are parallel), as many when odd (each line two spikes)
inline int bloomStarLines(int blades) {
  if(blades < kFewestBlades)
    return 0;
  return (blades % 2 == 0) ? blades / 2 : blades;
}

/// Line `line`'s angle, radians in the picture from its right toward its top: across an edge, which
/// lies between corners `rotation` + k turns / `blades` (sampleAperture's polygon)
inline float bloomStarAngle(int blades, float rotation, int line) {
  return rotation + (float(line) + 0.5f) * kApertureTurn / float(blades);
}

/// A spike's tap `k`'s weight (1 to kBloomStarTaps), before the star is normalised
inline float bloomStarWeight(int k) {
  return exp(-kBloomStarFalloff * float(k) / float(kBloomStarTaps));
}

/// The star's weights summed over `lines` lines, both ways along each: dividing by it keeps the light
inline float bloomStarNorm(int lines) {
  float sum = 0.0f;
  for(int k = 1; k <= kBloomStarTaps; k++)
    sum += bloomStarWeight(k);
  return 2.0f * float(lines) * sum;
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
