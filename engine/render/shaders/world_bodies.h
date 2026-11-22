// Other bodies round a planet that stands in the scene (the backdrop's bodies, scene/backdrop.hpp): moons
// and planets as spheres where they are, lit by the sun (the old renderer's world_bodies.h.slang). Not
// meshes: a ray is tested against them where it would otherwise see the sky (world_shading.h), and the
// sun's light at a point is what they leave of its disk. So a body has its phase from where the sun and
// the eye stand, goes dark in the planet's shadow, and darkens the ground it passes before the sun for.
// Read by the shaders and by C++ (world/body_light.cpp, render/tests).
#ifndef FV_WORLD_BODIES_H
#define FV_WORLD_BODIES_H

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <cmath>
namespace fv::render::shaderio {
using float3 = glm::vec3;
using glm::abs;
using glm::clamp;
using glm::cross;
using glm::dot;
using glm::floor;
using glm::length;
using glm::max;
using glm::min;
using std::acos;
using std::asin;
using std::atan2;
using std::sin;
using std::sqrt;
inline float lerp(float a, float b, float t) {
  return a + (b - a) * t;
}
#endif

// What a body is made of (GpuWorld::bodyLook's w): rock, cratered and mottled, or gas, banded
static const int kWorldBodyRock = 0;
static const int kWorldBodyGas  = 1;

// Where a ray from `origin` along `dir` (unit) meets the sphere at `centre`: the distance to its near
// side, or -1 when it misses or starts inside. The sphere is far off and large, so its distance from
// the ray is taken first: b * b - c loses the sphere's radius among the squares of its distance.
inline float worldBodyHit(float3 origin, float3 dir, float3 centre, float radius) {
  const float3 from  = origin - centre;
  const float  along = dot(from, dir);
  const float3 off   = from - dir * along;
  const float  disc  = radius * radius - dot(off, off);
  if(disc < 0.0F)
    return -1.0F;
  const float t = -along - sqrt(disc);
  return t > 0.0F ? t : -1.0F;
}

// The share of a disk of angular radius `a` hidden by one of angular radius `b` whose centre is `s`
// from its own (radians, small: taken as flat disks): none apart, all of it under a larger one, the
// ratio of their areas round a smaller one, the lens between.
inline float worldDiskCovered(float a, float b, float s) {
  if(s >= a + b)
    return 0.0F;
  if(s <= abs(b - a))
    return b >= a ? 1.0F : (b * b) / (a * a);
  const float a2   = a * a;
  const float b2   = b * b;
  const float x    = (a2 - b2 + s * s) / (2.0F * s);  // from a's centre to the chord they share
  const float y    = s - x;
  const float lens = a2 * acos(clamp(x / a, -1.0F, 1.0F)) - x * sqrt(max(a2 - x * x, 0.0F))
                     + b2 * acos(clamp(y / b, -1.0F, 1.0F)) - y * sqrt(max(b2 - y * y, 0.0F));
  return clamp(lens / (3.14159265F * a2), 0.0F, 1.0F);
}

// What the sphere at `centre` leaves of the sun's disk as `p` sees it: the sun toward `sunDirection`,
// its disk `sunAngularRadius` across the half. 1 with the sphere behind `p` or clear of the disk, 0
// in its full shadow, the penumbra between.
inline float worldSunPast(float3 p, float3 centre, float radius, float3 sunDirection, float sunAngularRadius) {
  const float3 to    = centre - p;
  const float  d     = length(to);
  const float  along = dot(to, sunDirection);
  if(d <= radius)
    return 0.0F;
  if(along <= 0.0F)
    return 1.0F;
  // the angle between them from the cross product: the cosine of a small angle has no digits left
  const float s = atan2(length(cross(to, sunDirection)), along);
  const float b = asin(min(radius / d, 1.0F));
  return 1.0F - worldDiskCovered(sunAngularRadius, b, s);
}

// Value noise on a lattice, 0 to 1, for a body's markings
inline float worldBodyHash(float3 p) {
  const float h = sin(dot(p, float3(127.1F, 311.7F, 74.7F))) * 43758.5453F;
  return h - floor(h);
}

inline float worldBodyNoise(float3 p) {
  const float3 i = floor(p);
  const float3 f = p - i;
  const float3 u = f * f * (float3(3.0F, 3.0F, 3.0F) - 2.0F * f);
  const float  a = lerp(worldBodyHash(i), worldBodyHash(i + float3(1.0F, 0.0F, 0.0F)), u.x);
  const float  b = lerp(worldBodyHash(i + float3(0.0F, 1.0F, 0.0F)), worldBodyHash(i + float3(1.0F, 1.0F, 0.0F)), u.x);
  const float  c = lerp(worldBodyHash(i + float3(0.0F, 0.0F, 1.0F)), worldBodyHash(i + float3(1.0F, 0.0F, 1.0F)), u.x);
  const float  d = lerp(worldBodyHash(i + float3(0.0F, 1.0F, 1.0F)), worldBodyHash(i + float3(1.0F, 1.0F, 1.0F)), u.x);
  return lerp(lerp(a, b, u.y), lerp(c, d, u.y), u.z);
}

// A body's albedo against its colour at the point of it whose normal is `n`: about 1 on average.
// Rock: dark plains among bright highlands, mottled finer. Gas: bands by latitude, pulled about.
// `seed` tells the bodies apart.
inline float worldBodyMarkings(float3 n, int kind, float seed) {
  const float3 at = n + float3(seed, seed * 1.7F, seed * 2.3F);
  if(kind == kWorldBodyGas) {
    const float pull = worldBodyNoise(at * 3.0F) - 0.5F;
    const float band = sin((n.y + 0.08F * pull) * 14.0F) * 0.5F + 0.5F;
    const float fine = sin((n.y + 0.05F * pull) * 47.0F) * 0.5F + 0.5F;
    return 0.72F + 0.4F * band + 0.12F * fine;
  }
  const float plains = clamp((worldBodyNoise(at * 2.2F) - 0.45F) * 6.0F, 0.0F, 1.0F);
  const float fine = 0.5F * worldBodyNoise(at * 9.0F) + 0.3F * worldBodyNoise(at * 21.0F) + 0.2F * worldBodyNoise(at * 47.0F);
  return lerp(0.62F, 1.15F, plains) * (0.8F + 0.4F * fine);
}

// How bright the body's surface is toward the eye where its normal is `n`, per unit of the sun's
// illuminance on a surface facing it and of the body's albedo: Lommel-Seeliger with a Lambert share,
// which keeps a full moon's limb as bright as its middle and still rounds a crescent. `toEye` and
// `toSun` are unit vectors from the point.
inline float worldBodyShade(float3 n, float3 toEye, float3 toSun) {
  const float cosSun = dot(n, toSun);
  const float cosEye = max(dot(n, toEye), 0.0F);
  if(cosSun <= 0.0F)
    return 0.0F;
  const float seeliger = cosSun / max(cosSun + cosEye, 1e-4F);
  return (0.6F * 2.0F * seeliger + 0.4F * cosSun) * (1.0F / 3.14159265F);
}

// How a body's surface of normal `n` is lit by another sphere (a body, or the planet) whose centre lies
// along unit `toSource` and whose angular radius has the sine `sinRadius`, per unit of that sphere's
// illuminance and of the body's albedo, toward any eye: Lambert's cosine over the sphere's disk, which
// across the surface's horizon is the usual quadratic, (x + s)^2 / 4s, meeting the cosine at x = s and
// nothing at x = -s. A wide neighbour's light rounds the terminator it draws on the body's dark side.
inline float worldBodyFillShade(float3 n, float3 toSource, float sinRadius) {
  const float x   = dot(n, toSource);
  const float s   = max(sinRadius, 1e-4F);
  float       lit = 0.0F;
  if(x >= s)
    lit = x;
  else if(x > -s)
    lit = (x + s) * (x + s) / (4.0F * s);
  return lit * (1.0F / 3.14159265F);
}

// 1 - the cosine of the half angle a sphere of `radius` subtends `distance` from its centre (1 from
// inside it), by the sine: a far sphere's cosine has no digits left. Its solid angle is 2 pi times this.
inline float worldBodyOneMinusCos(float distance, float radius) {
  if(distance <= radius)
    return 1.0F;
  const float sin2 = (radius * radius) / (distance * distance);
  return sin2 / (1.0F + sqrt(1.0F - sin2));
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
