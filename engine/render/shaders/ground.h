// The ground under the scene as the path tracer meets it (path_trace.slang's traceHit) and as a pick
// finds it (SelectionPass, for the pixel readout): an endless plane at a height, met from above,
// fading out over a disk about the scene's centre (the old renderer's ground.h.slang). Read by the
// shaders and by C++ (render/tests).
#ifndef FV_GROUND_H
#define FV_GROUND_H

#ifdef __cplusplus
#include <glm/glm.hpp>
namespace fv::render::shaderio {
using float2 = glm::vec2;
using float3 = glm::vec3;
using float4 = glm::vec4;
using glm::abs;
using glm::clamp;
using glm::length;
#endif

/// The ground's fade (the old renderer's groundFadeWeight): whole over this share of the disk's radius,
/// then falling linearly to nothing at its edge
static const float kGroundFadeWhole = 0.55F;
/// A ray this close to level (its direction's y) never meets the ground
static const float kGroundGrazing = 1e-6F;
/// The ground is met before the scene's own hit only when nearer by this share of the distance: a
/// scene's floor at its lowest point, where the ground lies too, wins the tie rounding would decide
static const float kGroundMargin = 1e-4F;

/// How much of the ground there is at the point `xz` (its x and z) of a ground `ground` (PathFrame's:
/// x its height, y and z its fade disk's centre, w the disk's radius, 0 for none): 1 everywhere without
/// a disk
inline float groundShare(float4 ground, float2 xz) {
  if(ground.w <= 0.0F)
    return 1.0F;
  const float d = length(xz - float2(ground.y, ground.z)) / ground.w;
  return clamp((1.0F - d) / (1.0F - kGroundFadeWhole), 0.0F, 1.0F);
}

/// Where a ray from `origin` along `direction` meets the ground at `height` before `tMax`, along it; -1
/// where it doesn't: from below it is never met
inline float groundAlong(float height, float3 origin, float3 direction, float tMax) {
  if(origin.y <= height || abs(direction.y) <= kGroundGrazing)
    return -1.0F;
  const float t = (height - origin.y) / direction.y;
  return t > 0.0F && t < tMax ? t : -1.0F;
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
