// The ground grid drawn over the picture (selection.slang's grid; the old renderer's GridHelperVk, a
// Blender-like floor grid): the world's floor (y = 0) lined at every power of ten metres from a tenth
// to a kilometre, each family faded out as its cells grow too small on screen to tell apart, the
// finest shown faint and the next plainer (Blender's levels, chosen by what the eye sees), and the
// world's X and Z axes along the floor and its Y axis upright through the origin in their colours
// over them. A line is kGridLinePixels wide on screen however far off it lies. Read by the shader and
// by C++ (render/tests).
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
using glm::sqrt;
#endif

/// The floor the grid lies on, as the old renderer's: the world's, whatever the scene stands on
static const float kGridFloor = 0.0F;
/// Metres between the finest family's lines, each family's ten times the one before's, and how many
/// families there are: a tenth of a metre, a metre, 10, 100 and 1000 m
static const float kGridFinest     = 0.1F;
static const float kGridFamilyStep = 10.0F;
static const int   kGridFamilies   = 5;
/// The first two families' spacings, metres: the lines a figure is measured against close up
static const float kGridMinor = kGridFinest;
static const float kGridMajor = kGridFinest * kGridFamilyStep;
/// A line's width on screen, pixels
static const float kGridLinePixels = 1.0F;
/// Lines fade out as their cells shrink from this many pixels across to half that, and are gone below it
static const float kGridCellPixels = 12.0F;
/// How much of the picture each kind of line covers where it is whole: the finest family shown faint,
/// a family whose finer one shows too plainer, the axes plain
static const float kGridMinorAlpha = 0.22F;
static const float kGridMajorAlpha = 0.45F;
static const float kGridAxisAlpha  = 0.85F;
/// The lines' colours as the picture shows them (sRGB-encoded): grey, and the X axis red, the Y axis
/// green and the Z axis blue (the axis gizmo's, the old app's --axis colours)
static const float3 kGridLineColor = float3(0.62F, 0.62F, 0.62F);
static const float3 kGridXColor    = float3(0.898F, 0.380F, 0.416F);
static const float3 kGridYColor    = float3(0.486F, 0.780F, 0.420F);
static const float3 kGridZColor    = float3(0.302F, 0.639F, 1.0F);
/// A footprint is taken as at least this, metres: a pixel no wider never divides by nothing
static const float kGridLeastFootprint = 1e-9F;

/// How much of a pixel `footprint` metres across a line `offset` metres from its centre covers
inline float gridAxisCover(float offset, float footprint) {
  const float half = 0.5F * kGridLinePixels * footprint;
  return clamp((half + 0.5F * footprint - abs(offset)) / max(footprint, kGridLeastFootprint), 0.0F, 1.0F);
}

/// How much a family of lines `spacing` apart shows where a pixel is `footprint` metres across: whole
/// while its cells are kGridCellPixels across or more, none at half that
inline float gridFamilyShown(float spacing, float footprint) {
  const float cells = spacing / max(footprint * kGridCellPixels, kGridLeastFootprint);  // 1: kGridCellPixels across
  return clamp(2.0F * cells - 1.0F, 0.0F, 1.0F);
}

/// How much of a pixel `footprint` metres across a family of lines `spacing` apart covers at `c` (a
/// coordinate across them, metres), and how much of that their cells' size on screen leaves
inline float gridLineCover(float c, float spacing, float footprint) {
  const float toLine = abs(c / spacing - floor(c / spacing + 0.5F)) * spacing;  // metres to the nearest
  return gridAxisCover(toLine, footprint) * gridFamilyShown(spacing, footprint);
}

/// The grid at the floor's point `xz` (metres), a pixel there `footprint` metres across: rgb the colour
/// it lays over the picture, a how much of it
inline float4 gridColor(float2 xz, float footprint) {
  float alpha   = 0.0F;
  float spacing = kGridFinest;
  float finer   = 0.0F;  // how much the family before shows: this one is plainer for it
  for(int family = 0; family < kGridFamilies; ++family) {
    const float cover = max(gridLineCover(xz.x, spacing, footprint), gridLineCover(xz.y, spacing, footprint));
    alpha             = max(alpha, cover * (kGridMinorAlpha + (kGridMajorAlpha - kGridMinorAlpha) * finer));
    finer             = gridFamilyShown(spacing, footprint);
    spacing *= kGridFamilyStep;
  }
  // an axis's line, kept however small the cells
  const float alongX = gridAxisCover(xz.y, footprint);  // the X axis: z = 0
  const float alongZ = gridAxisCover(xz.x, footprint);  // the Z axis: x = 0
  float4      out    = float4(kGridLineColor, alpha);
  if(alongZ * kGridAxisAlpha > out.w)
    out = float4(kGridZColor, alongZ * kGridAxisAlpha);
  if(alongX * kGridAxisAlpha > out.w)
    out = float4(kGridXColor, alongX * kGridAxisAlpha);
  return out;
}

/// The Y axis, upright through the origin, as a ray from `origin` along `direction` (unit length) passes
/// it: x the distance between them where they come nearest, metres; y how far along the ray that is; z
/// the height there on the axis. y is -1 where the ray runs along the axis, or passes it behind the eye.
inline float3 gridYAxisNearest(float3 origin, float3 direction) {
  const float across = 1.0F - direction.y * direction.y;  // the ray's run across the axis, squared
  if(across <= kGridLeastFootprint)
    return float3(0.0F, -1.0F, 0.0F);
  const float along  = direction.x * origin.x + direction.y * origin.y + direction.z * origin.z;
  const float t      = (direction.y * origin.y - along) / across;
  const float height = (origin.y - direction.y * along) / across;
  if(t <= 0.0F)
    return float3(0.0F, -1.0F, 0.0F);
  const float3 apart = float3(origin.x + direction.x * t, origin.y + direction.y * t - height, origin.z + direction.z * t);
  return float3(sqrt(apart.x * apart.x + apart.y * apart.y + apart.z * apart.z), t, height);
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
