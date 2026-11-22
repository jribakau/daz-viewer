// Local exposure's grid and curve (the old renderer's local_exposure.h.slang): shadows lifted and
// highlights held region by region, as a photographer dodges and burns a print. A bilateral grid
// (Chen, Paris and Durand 2007; Unreal's local exposure): the light's log luminance, in stops from mid
// grey after the tone map's exposure, averaged over cells of the picture by bins of that luminance,
// blurred a cell and a bin each way, and read back at each pixel's own place and luminance. That is
// the brightness of the region the pixel belongs to, a region ending where the luminance jumps by more
// than a bin or two, so a dark face against a bright wall is a region of its own and no halo forms
// round it. The region's level goes through a curve (localExposureGain) that leaves mid-tones alone
// and brings a region further out back toward mid grey; every pixel of the region gets its gain, so
// its texture keeps its contrast. Read by local_exposure.slang, develop.slang and C++
// (render/local_exposure_pass.*, render/tests).
#ifndef FV_LOCAL_EXPOSURE_H
#define FV_LOCAL_EXPOSURE_H

// mid grey, the level the curve pivots on after the exposure
#ifdef __cplusplus
#include "engine/render/shaders/mid_grey.h"
#else
#include "mid_grey.h"
#endif

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
namespace fv::render::shaderio {
using float2 = glm::vec2;
using std::clamp;
using std::exp2;
using std::floor;
using std::log2;
using std::max;
using std::min;
using std::round;
#define FV_EXPOSURE_GRID const float2*  // the grid, read: const in C++, which Slang's pointers aren't
#else
#define FV_EXPOSURE_GRID float2*
#endif

/// The grid's cells down the picture's height: a region is about a fortieth of the frame, a face's
/// size in a portrait. Fewer, regions blur across a figure; more, the grid follows texture.
static const int kLocalExposureRows = 40;
/// A cell's side at least this, pixels: a small picture's cells hold enough blocks to average
static const int kLocalExposureLeastCell = 8;
/// A cell's luminance bins, and the stops from mid grey they span, kLocalExposureLowest to
/// kLocalExposureHighest: 0.75 stops a bin, from deep shadow to a lamp
static const int   kLocalExposureBins    = 32;
static const float kLocalExposureLowest  = -16.0f;
static const float kLocalExposureHighest = 8.0f;
/// Stops each side of mid grey the curve leaves alone, and its knee's half-width, stops: it bends over
/// twice this, so it has no corner
static const float kLocalExposureKnee = 1.0f;
static const float kLocalExposureSoft = 0.5f;
/// At an amount of 1, the share of each stop past the knee taken back; below 1, so no tone overtakes
/// another
static const float kLocalExposureSlope = 0.6f;
/// The most a region is moved, stops either way: past it a lifted shadow is all noise
static const float kLocalExposureMostGain = 3.0f;
/// The stops a pixel's luminance is held within either way: black is very dark, not minus infinity
static const float kLocalExposureReach = 24.0f;
/// The least luminance taken as one, below which all is equally black (2^-40: past the reach)
static const float kLocalExposureDarkest = 1e-12f;
/// The splat's fixed point: a block's stops in 1/256ths, summed in integers (groupshared atomics)
static const float kLocalExposureFixed = 256.0f;
/// The blocks a region's level needs counted where a pixel reads it, or it takes its own: a bin the
/// blur barely reached
static const float kLocalExposureLeastBlocks = 1e-3f;
/// The splat's workgroup, a side: one a cell, looping over its 2x2 blocks; the blur's, a thread a bin
static const int kLocalExposureGroup     = 16;
static const int kLocalExposureBlurGroup = 64;

/// A cell's side in pixels for a picture `height` tall: kLocalExposureRows of them down it, so a region
/// is the same share of the frame at every size; even, as the splat reads 2x2 blocks
inline int localExposureCellSize(int height) {
  const int cell = max(kLocalExposureLeastCell, (height + kLocalExposureRows - 1) / kLocalExposureRows);
  return cell + (cell & 1);
}

/// The cells across a side of `side` pixels
inline int localExposureCells(int side, int cell) {
  return (side + cell - 1) / cell;
}

/// A luminance as stops from mid grey after `exposure`, within kLocalExposureReach
inline float localExposureStops(float luminance, float exposure) {
  const float exposed = max(luminance * exposure, kLocalExposureDarkest);
  return clamp(log2(exposed / kMidGrey), -kLocalExposureReach, kLocalExposureReach);
}

/// Stops' place among the bins, continuous, bin k's centre at k: where a pixel reads the grid
inline float localExposureBinCoord(float stops) {
  const float bins = float(kLocalExposureBins);
  return clamp((stops - kLocalExposureLowest) / (kLocalExposureHighest - kLocalExposureLowest) * bins - 0.5f, 0.0f, bins - 1.0f);
}

/// The bin a block of `stops` is counted in
inline int localExposureBin(float stops) {
  const int bin =
      int(floor((stops - kLocalExposureLowest) / (kLocalExposureHighest - kLocalExposureLowest) * float(kLocalExposureBins)));
  return clamp(bin, 0, kLocalExposureBins - 1);
}

/// `stops` in the splat's fixed point
inline int localExposureFixed(float stops) {
  return int(round(stops * kLocalExposureFixed));
}

/// The grid's index of cell (x, y)'s `bin`, its cells `cellsX` across: a cell's bins in a row
inline int localExposureIndex(int x, int y, int bin, int cellsX) {
  return (y * cellsX + x) * kLocalExposureBins + bin;
}

/// The blur's weight `d` cells or bins off the centre (-1, 0, 1): 1 2 1 over 4
inline float localExposureBlurWeight(int d) {
  return d == 0 ? 0.5f : 0.25f;
}

/// `u` stops past the knee, bent over [-kLocalExposureSoft, kLocalExposureSoft] so the curve has no
/// corner: 0 below, `u` above
inline float localExposureSoftKnee(float u) {
  if(u <= -kLocalExposureSoft)
    return 0.0f;
  if(u >= kLocalExposureSoft)
    return u;
  return (u + kLocalExposureSoft) * (u + kLocalExposureSoft) / (4.0f * kLocalExposureSoft);
}

/// The gain in stops for a region `level` stops from mid grey: lifted by `shadows` below the knee,
/// held by `highlights` above it (each 0 to 1). The region's new level, level + gain, never falls as
/// its level rises (the slope is at least 1 - kLocalExposureSlope), so no tone overtakes another.
inline float localExposureGain(float level, float shadows, float highlights) {
  const float lift = min(kLocalExposureSlope * shadows * localExposureSoftKnee(-level - kLocalExposureKnee), kLocalExposureMostGain);
  const float hold =
      min(kLocalExposureSlope * highlights * localExposureSoftKnee(level - kLocalExposureKnee), kLocalExposureMostGain);
  return lift - hold;
}

/// The level in stops of the region pixel (`x`, `y`) of `stops` belongs to: the blurred grid
/// `regions` (cells of `cell` pixels, `cellsX` x `cellsY`) read at the pixel's centre and its stops,
/// trilinear (cell k's centre at k + 0.5 cells, each corner weighed by the blocks it holds); with
/// next to none there, its own
inline float localExposureLevel(FV_EXPOSURE_GRID regions, int cellsX, int cellsY, int cell, int x, int y, float stops) {
  const float gx = (float(x) + 0.5f) / float(cell) - 0.5f;
  const float gy = (float(y) + 0.5f) / float(cell) - 0.5f;
  const float gz = localExposureBinCoord(stops);
  const int   x0 = int(floor(gx)), y0 = int(floor(gy)), z0 = int(floor(gz));
  const float tx = gx - float(x0), ty = gy - float(y0), tz = gz - float(z0);
  float2      at = float2(0.0f, 0.0f);
  for(int dy = 0; dy <= 1; dy++)
    for(int dx = 0; dx <= 1; dx++)
      for(int dz = 0; dz <= 1; dz++) {
        const int   cx = clamp(x0 + dx, 0, cellsX - 1);
        const int   cy = clamp(y0 + dy, 0, cellsY - 1);
        const int   b  = min(z0 + dz, kLocalExposureBins - 1);
        const float w  = (dx != 0 ? tx : 1.0f - tx) * (dy != 0 ? ty : 1.0f - ty) * (dz != 0 ? tz : 1.0f - tz);
        at += w * regions[localExposureIndex(cx, cy, b, cellsX)];
      }
  return at.y > kLocalExposureLeastBlocks ? at.x / at.y : stops;
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
