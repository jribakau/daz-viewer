// A shadow ray toward a light, from where it leaves the surface. A light sample is drawn from the
// point a ray met, but its shadow ray leaves from a point lifted off it (the shadow terminator's, and
// off the face), which can be nearer the light than the light sample's stop short of it: along the
// sample's own direction, as far, it would meet an emitting triangle it was drawn on. Read by the path
// tracer and by C++ (render/tests).
#ifndef FV_SHADOW_RAY_H
#define FV_SHADOW_RAY_H

#ifdef __cplusplus
#include <glm/glm.hpp>
namespace fv::render::shaderio {
using float3 = glm::vec3;
#endif

/// A shadow ray: its direction, and how far it goes
struct ShadowRay {
  float3 direction;
  float  tMax;
};

/// The shadow ray from `origin` toward a light sampled from `pos` along `toLight`, its shadow ray
/// `tMax` long from there: aimed again from `origin` at where that ray stops, and as far, so it stops
/// at the same point. One toward a light past everything (`tMax` at `far` or past it) goes on along
/// `toLight`, as does one from right where it would stop.
inline ShadowRay shadowRayFrom(float3 origin, float3 pos, float3 toLight, float tMax, float far) {
  ShadowRay ray = {};
  ray.direction = toLight;
  ray.tMax      = tMax;
  if(tMax < far) {
    const float3 span  = pos + toLight * tMax - origin;
    const float  reach = length(span);
    ray.tMax           = reach;
    if(reach > 0.0F)
      ray.direction = span / reach;
  }
  return ray;
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
