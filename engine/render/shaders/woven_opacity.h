// A woven cutout's opacity seen along a direction (the old renderer's woven_opacity.h.slang): a
// material's base colour alpha where it is a weave (scene::Material::woven: sheer cloth, a mesh). The
// cloth is two sets of round, opaque threads crossing at right angles in its plane, the warp along
// the tangent and the weft across it, each covering c of the surface head-on, so the authored
// opacity is what the two leave closed, 1 - (1 - c)^2. Seen at a slant across a set, the gaps between
// its threads foreshorten while the threads' round sections don't: its cover becomes
// c |v x t| / |v . n|, up to 1. A sheer stocking closes up toward the leg's outline, as nylon does; a
// hole (0) and solid cloth (1) stay as they are. It is the same from either side and either way
// along the ray, so camera rays and shadow rays agree. Read by the path tracer and by C++
// (render/tests).
#ifndef FV_WOVEN_OPACITY_H
#define FV_WOVEN_OPACITY_H

#ifdef __cplusplus
#include <glm/glm.hpp>
namespace fv::render::shaderio {
using float3 = glm::vec3;
using glm::abs;
using glm::min;
using glm::sqrt;
#endif

/// The least squared length the tangent's share in the cloth's plane has for a warp: less, and it
/// lies along the normal, and any axis in the plane serves
static const float kMinWarpAcross2 = 1e-12F;
/// A normal's x below this leaves the x axis far enough from it to cross for that axis; otherwise y
static const float kAxisAwayFromNormal = 0.9F;
/// A ray this close to the cloth's plane (the cosine of its angle to the normal) meets the threads
/// side on: the cloth is whole
static const float kSideOn = 1e-6F;

/// What a weave of `opacity` head-on stops of a ray along `v`, its normal `n` and its warp `t` in the
/// same frame, of any length. `t` need not be square to `n`; where it lies along `n`, any axis in
/// the plane serves.
inline float wovenOpacity(float opacity, float3 v, float3 n, float3 t) {
  if(opacity <= 0.0F || opacity >= 1.0F)
    return opacity;
  n           = normalize(n);
  v           = normalize(v);
  float3 warp = t - n * dot(n, t);
  if(dot(warp, warp) < kMinWarpAcross2)
    warp = abs(n.x) < kAxisAwayFromNormal ? cross(n, float3(1.0F, 0.0F, 0.0F)) : cross(n, float3(0.0F, 1.0F, 0.0F));
  warp                = normalize(warp);
  const float3 weft   = cross(n, warp);
  const float  facing = abs(dot(v, n));
  if(facing < kSideOn)
    return 1.0F;
  const float headOn    = 1.0F - sqrt(1.0F - opacity);  // one set's cover seen along the normal
  const float warpCover = min(1.0F, headOn * length(cross(v, warp)) / facing);
  const float weftCover = min(1.0F, headOn * length(cross(v, weft)) / facing);
  return 1.0F - (1.0F - warpCover) * (1.0F - weftCover);
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
