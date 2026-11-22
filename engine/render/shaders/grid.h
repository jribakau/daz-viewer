// The ground grid drawn over the picture (selection.slang's grid; the old renderer's GridHelperVk, a
// Blender-like floor grid): lines a tenth of a metre and a metre apart on the floor, each faded out as
// its cells grow too small on screen to tell apart, and the floor's X and Z axes in their colours over
// them. A line is kGridLinePixels wide on screen however far off it lies. Read by the shader and by C++
// (render/tests).
#ifndef FV_GRID_H
#define FV_GRID_H

#ifdef __cplusplus
#include <glm/glm.hpp>
namespace fv::render::shaderio {
using float2 = glm::vec2;
using float3 = glm::vec3;
using float4 = glm::vec4;
using glm::abs;
using glm::clamp;
using glm::floor;
using glm::max;
using glm::min;
#endif

/// Metres between the grid's minor lines and between its major ones
static const float kGridMinor = 0.1F;
static const float kGridMajor = 1.0F;
/// A line's width on screen, pixels
static const float kGridLinePixels = 1.0F;
/// Lines fade out as their cells shrink from this many pixels across to half that, and are gone below it
static const float kGridCellPixels = 12.0F;
/// How much of the picture each kind of line covers where it is whole: the minor faint, the axes plain
static const float kGridMinorAlpha = 0.22F;
static const float kGridMajorAlpha = 0.45F;
static const float kGridAxisAlpha  = 0.85F;
/// The lines' colours as the picture shows them (sRGB-encoded): grey, and the X axis red and the Z
/// axis blue (the old renderer's, and the axis gizmo's)
static const float3 kGridLineColor = float3(0.62F, 0.62F, 0.62F);
static const float3 kGridXColor    = float3(0.898F, 0.380F, 0.416F);
static const float3 kGridZColor    = float3(0.302F, 0.639F, 1.0F);
/// A footprint is taken as at least this, metres: a pixel no wider never divides by nothing
static const float kGridLeastFootprint = 1e-9F;

/// How much of a pixel `footprint` metres across a family of lines `spacing` apart covers at `c` (a
/// coordinate across them, metres), and how much of that their cells' size on screen leaves
inline float gridLineCover(float c, float spacing, float footprint) {
  const float toLine = abs(c / spacing - floor(c / spacing + 0.5F)) * spacing;  // metres to the nearest
  const float half   = 0.5F * kGridLinePixels * footprint;
  const float cover  = clamp((half + 0.5F * footprint - toLine) / max(footprint, kGridLeastFootprint), 0.0F, 1.0F);
  const float cells  = spacing / max(footprint * kGridCellPixels, kGridLeastFootprint);  // 1: kGridCellPixels across
  return cover * clamp(2.0F * cells - 1.0F, 0.0F, 1.0F);
}

/// The grid at the floor's point `xz` (metres), a pixel there `footprint` metres across: rgb the colour
/// it lays over the picture, a how much of it
inline float4 gridColor(float2 xz, float footprint) {
  const float minor = max(gridLineCover(xz.x, kGridMinor, footprint), gridLineCover(xz.y, kGridMinor, footprint));
  const float major = max(gridLineCover(xz.x, kGridMajor, footprint), gridLineCover(xz.y, kGridMajor, footprint));
  // an axis's line, kept however small the cells: within half a line of 0
  const float half = 0.5F * kGridLinePixels * footprint;
  const float alongX = clamp((half + 0.5F * footprint - abs(xz.y)) / max(footprint, kGridLeastFootprint), 0.0F, 1.0F);  // the X axis: z = 0
  const float alongZ = clamp((half + 0.5F * footprint - abs(xz.x)) / max(footprint, kGridLeastFootprint), 0.0F, 1.0F);  // the Z axis: x = 0
  float4 out = float4(kGridLineColor, max(minor * kGridMinorAlpha, major * kGridMajorAlpha));
  if(alongZ * kGridAxisAlpha > out.w)
    out = float4(kGridZColor, alongZ * kGridAxisAlpha);
  if(alongX * kGridAxisAlpha > out.w)
    out = float4(kGridXColor, alongX * kGridAxisAlpha);
  return out;
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
