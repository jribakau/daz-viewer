// What a planet under the scene does to its sky (the old renderer's gltf_pathtrace.slang world* functions):
// the other bodies in it, spheres a ray that escapes the scene meets, lit by the sun with their phase, dark
// in the planet's shadow and lit on their dark side by the planet and each other (GpuWorld::bodyFill), and
// what they leave of the sun's disk where they pass before it. And one of the two places the physical sky
// comes in (the sky lane's, which this leaves as it is): the sun's light through the air over a point
// (worldSunThrough); the other, the air between the eye and what it sees, is world_path.h's worldAir.
// Read by the shaders and by C++ (render/tests/world_sky_test.cpp).
#ifndef FV_WORLD_SKY_H
#define FV_WORLD_SKY_H

#include "world_bodies.h"
#include "world_io.h"

#ifdef __cplusplus
#include <glm/glm.hpp>
namespace fv::render::shaderio {
using float3 = glm::vec3;
using float4 = glm::vec4;
#endif

/// A body's place and its look, as the frame has them
inline float3 worldBodyCentre(GpuWorld world, int i) {
  return float3(world.bodyPlace[i].x, world.bodyPlace[i].y, world.bodyPlace[i].z);
}

/// The nearest of the planet's other bodies a ray meets: which, -1 for none, and how far along it
struct BodyAlong {
  int   body;
  float t;
};

/// The nearest body a ray from `origin` along `dir` (unit) meets before `tMax`
inline BodyAlong worldBodyAlong(GpuWorld world, float3 origin, float3 dir, float tMax) {
  BodyAlong found;
  found.body = -1;
  found.t    = tMax;
  for(int i = 0; i < int(min(world.bodyCount, kWorldBodies)); ++i) {
    const float d = worldBodyHit(origin, dir, worldBodyCentre(world, i), world.bodyPlace[i].w);
    if(d > 0.0F && d < found.t) {
      found.t    = d;
      found.body = i;
    }
  }
  return found;
}

/// What the bodies leave of the sun's disk at `pos`, the sun toward `toSun` with its disk
/// `sunAngularRadius` across the half (all but body `but`, a body's own: -1 none): one before it takes its
/// share of the disk, its penumbra too
inline float worldBodiesSunShare(GpuWorld world, float3 pos, float3 toSun, float sunAngularRadius, int but) {
  float share = 1.0F;
  for(int i = 0; i < int(min(world.bodyCount, kWorldBodies)); ++i)
    if(i != but)
      share *= worldSunPast(pos, worldBodyCentre(world, i), world.bodyPlace[i].w, toSun, sunAngularRadius);
  return share;
}

/// The radiance body `i` sends back along `-dir` where a ray from `origin` meets it `t` along, per unit of
/// the sun's irradiance on a surface facing it: the sun's light on its face (its phase, nothing where the
/// planet or another body stands before the sun) and, on its dark side, what the others and the planet
/// give it (GpuWorld::bodyFill), times its colour and its markings
inline float3 worldBodyRadiance(GpuWorld world, int i, float3 origin, float3 dir, float t, float3 toSun, float sunAngularRadius) {
  const float3 centre = worldBodyCentre(world, i);
  const float3 point  = origin + dir * t;
  const float3 n      = normalize(point - centre);
  const float3 planet = float3(world.planet.x, world.planet.y, world.planet.z);
  const float  lit    = worldSunPast(point, planet, world.planet.w, toSun, sunAngularRadius)
                        * worldBodiesSunShare(world, point, toSun, sunAngularRadius, i);
  float3       light  = float3(1.0F, 1.0F, 1.0F) * (worldBodyShade(n, -dir, toSun) * lit);
  for(int k = 0; k < int(min(world.bodyCount, kWorldBodies)); ++k) {
    const float4 fill = world.bodyFill[i * int(kWorldBodies) + k];
    if(fill.x <= 0.0F && fill.y <= 0.0F && fill.z <= 0.0F)
      continue;
    // the planet in the body's own slot, another body in its
    float3 source = planet;
    float  radius = world.planet.w;
    if(k != i) {
      source = worldBodyCentre(world, k);
      radius = world.bodyPlace[k].w;
    }
    const float3 to = source - centre;
    const float  d  = length(to);
    light += float3(fill.x, fill.y, fill.z) * worldBodyFillShade(n, to / d, min(radius / d, 1.0F));
  }
  const float4 look = world.bodyLook[i];
  return float3(look.x, look.y, look.z) * worldBodyMarkings(n, int(look.w), float(i) + 1.0F) * light;
}

/// What the air leaves of the sun's light on its way to `pos` and what the bodies before it leave of its
/// disk. The air's share is the physical sky's (its transmittance over the point, nothing past the
/// planet's terminator), which isn't here yet: the bodies' alone.
inline float worldSunThrough(GpuWorld world, float3 pos, float3 toSun, float sunAngularRadius) {
  if(world.bodyCount == 0u)
    return 1.0F;
  return worldBodiesSunShare(world, pos, toSun, sunAngularRadius, -1);
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
