// What the selection's pass sees, and how it outlines what is selected (selection.slang): a surface
// the camera's ray meets stops it where it is opaque enough (selectionStops), and the selected prop's
// outline is drawn around the pixels where it is what the camera sees, from a window of the pixels
// about each one (outlineBit, outlineCover; the old renderer's silhouette, a Sobel filter of the same
// mask, drew its edge across the boundary). Read by the shader and by C++ (render/tests).
#ifndef FV_SELECTION_H
#define FV_SELECTION_H

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <cstdint>
namespace fv::render::shaderio {
using float3 = glm::vec3;
using glm::clamp;
using glm::min;
using glm::sqrt;
#endif

/// A surface stops a pick, and shows in the selection's outline, where it is at least this opaque
/// (its cut-out's, its base colour's alpha): a click through a leaf's cut-out, or a sheer film, goes
/// on to what is behind it, as a shadow ray goes on through what that leaves open. Half: the old
/// renderer's guides took an alpha-blend texel for a surface from half its opacity.
static const float kSelectionOpacity = 0.5F;

/// How far the outline's window reaches from its pixel, in pixels: its side is 2 kOutlineReach + 1. A
/// pixel past it is kOutlineReach + 1 away or more, which kOutlineWidth's outline never reaches.
static const int kOutlineReach = 2;
static const int kOutlineSide  = 2 * kOutlineReach + 1;
/// The outline's width outside the selection, in pixels: two whole, then its last half pixel fading
/// out, so its edge is smooth however the selection's pixels step
static const float kOutlineWidth = 2.5F;
/// The outline's colour as the picture shows it (sRGB-encoded): the old renderer's silhouette's orange
static const float3 kOutlineColor = float3(0.933F, 0.580F, 0.180F);

/// Whether a surface of `opacity` stops the selection pass's ray
inline bool selectionStops(float opacity) {
  return opacity >= kSelectionOpacity;
}

/// The bit of an outline window that stands for the pixel `dx` right and `dy` down of its centre,
/// each within kOutlineReach
inline uint32_t outlineBit(int dx, int dy) {
  return uint32_t(1) << uint32_t((dy + kOutlineReach) * kOutlineSide + dx + kOutlineReach);
}

/// How much of the outline's colour a pixel takes over the picture, from the pixels about it that
/// show the selected prop (`window`: outlineBit(dx, dy) set for each): none where it shows it itself,
/// all within kOutlineWidth of the nearest that does, by the distance between their centres, and
/// none past half a pixel more
inline float outlineCover(uint32_t window) {
  if((window & outlineBit(0, 0)) != uint32_t(0))
    return 0.0F;
  int nearest2 = kOutlineSide * kOutlineSide;  // farther than any pixel of the window
  for(int dy = -kOutlineReach; dy <= kOutlineReach; ++dy)
    for(int dx = -kOutlineReach; dx <= kOutlineReach; ++dx)
      if((window & outlineBit(dx, dy)) != uint32_t(0))
        nearest2 = min(nearest2, dx * dx + dy * dy);
  return clamp(kOutlineWidth + 0.5F - sqrt(float(nearest2)), 0.0F, 1.0F);
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
