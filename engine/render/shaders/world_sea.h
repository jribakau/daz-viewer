// A planet's sea and its lakes and rivers as the path tracer meets them (the old renderer's
// world_sea.h.slang, with what it took of ground.h.slang and water_optics.h.slang: the water's optics, its
// waves, their caustics).
//
// The sea is no mesh. It is the sphere at the planet's sea level, which a ray meets by itself, and
// everything under it is in the water: a path's ray refracts at the surface, is charged the water's
// extinction and takes the light it scatters, a shadow ray crosses it straight with its Fresnel share and
// the caustic the surface focuses, and a camera under it starts in it. A planet's lakes and rivers are
// meshes (a lake's outline is where the ground comes up through its level, which no sphere says), and a
// path that meets one is at the water's surface as at the sea's; what is asked of the water from there on
// is asked of the sea's sphere made as much larger as that water stands over the sea (worldSeaAt).
//
//   * the waves are in the surface's normal and in its caustics, not in its shape: the surface a ray meets
//     is the sphere. A reflection the tilted normal would send under the sphere is not taken, so a path
//     is always on the side of the surface it believes it is.
//   * heights are distances from the sphere, taken from the point of it straight over its centre (`top`)
//     so that near it, where the scene is, they keep a float's whole precision: the centre is tens of
//     kilometres off, and a distance from it is only good to millimetres.
//   * the waves are a plane's, laid on the sphere from the three axes' planes and blended where two meet
//     (within 30 degrees of an axis there is one); the caustic is worked out on the plane that touches the
//     sphere over the lit point.
//
// The waves travel in a wind (seaWaterMotion: the frame's moment and the waves' way), a swell
// kSeaSwellScale times as long as a pond's turning over that much slower. The water's optics, its noise,
// its swell and ripples and their caustics' numbers are the ground's water's (water_optics.h and
// ground_water.h): one water, met as a body over the floor or as a planet's sea.
//
// Read by the shaders and by C++ (render/tests/world_sea_test.cpp).
#ifndef FV_WORLD_SEA_H
#define FV_WORLD_SEA_H

#include "ground_water.h"  // the water's optics (water_optics.h) and its waves, the ground's water's
#include "world_io.h"

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
namespace fv::render::shaderio {
using float2 = glm::vec2;
using float3 = glm::vec3;
using int2   = glm::ivec2;
using uint2  = glm::uvec2;
using glm::abs;
using glm::clamp;
using glm::cross;
using glm::dot;
using glm::exp;
using glm::floor;
using glm::length;
using glm::max;
using glm::min;
using glm::normalize;
using std::cos;
using std::exp;
using std::sin;
using std::sqrt;
inline float saturate(float x) {
  return glm::clamp(x, 0.0f, 1.0f);
}
#define FV_SEA_LOOP
#else
// a loop the driver is told to keep: unrolled, each of its calls is a copy of the waves' work, and the sea
// doubled the old path tracer's build
#define FV_SEA_LOOP [loop]
#endif

// ---- water as a medium: water_optics.h's, the ground's water's too, and what a sea has more

/// The particles in a sea's water: what they scatter, per metre, the same in every band, and how far
/// forward (Henyey-Greenstein's g). Coastal water: the sea's own molecules alone are the clearest ocean's,
/// in which the sun draws no shafts.
static const float kSeaParticles       = 0.04F;
static const float kSeaParticleForward = 0.85F;
/// What a ray loses to the sea, per metre: the particles' forward peak leaves light going the way it
/// went, so only the rest of their scattering counts as lost (the similarity relation)
static const float3 kSeaExtinction = kWaterExtinction + float3(1.0F, 1.0F, 1.0F) * (kSeaParticles * (1.0F - kSeaParticleForward));
static const float kSeaPi = 3.14159265F;

/// The particles' phase function, per steradian (Henyey-Greenstein)
inline float seaParticlePhase(float cosTheta) {
  const float g = kSeaParticleForward;
  const float d = 1.0F + g * g - 2.0F * g * cosTheta;
  return (1.0F - g * g) / (4.0F * kSeaPi * d * sqrt(d));
}

/// What a metre of the sea sends on of light that meets it at `cosTheta` to the way it is sent, per
/// steradian: its molecules' share and its particles'
inline float3 seaScattered(float cosTheta) {
  return kWaterScattering * waterMoleculePhase(cosTheta) + float3(1.0F, 1.0F, 1.0F) * (kSeaParticles * seaParticlePhase(cosTheta));
}

/// The water's surface's reflection as a path takes it (world_path.h's worldWaterCross): a slope drawn from
/// a Gaussian of `variance` per axis (what the footprint averages out of the waves) tilts the waves' normal
/// `n` (on the side the ray comes from), and the ray is mirrored about the facet so tilted by Fresnel's
/// share from index `n1` into `n2`, its weight 1. What that sends from `toEye` toward `toLight` (both on
/// n's side), per steradian: the light it brings back from there per unit of radiance, its cosine in (the
/// glossy lobe a light sample weighs), which with a weight of 1 is also the density the reflected ray goes
/// there with (the light sample's MIS partner). The old renderer's waterSurfaceMaterial, its Gaussian
/// slopes Beckmann's with alpha^2 = 2 variance, lit by its light samples; none for a mirror (no variance),
/// whose light only its reflected ray finds.
inline float seaReflectionDensity(float3 n, float variance, float3 toEye, float3 toLight, float n1, float n2) {
  if(!(variance > 0.0F) || dot(toEye, n) <= 0.0F || dot(toLight, n) <= 0.0F)
    return 0.0F;
  const float3 h    = normalize(toEye + toLight);
  const float  cosH = dot(h, n);
  const float  vh   = dot(toEye, h);
  if(cosH <= 0.0F || vh <= 0.0F)
    return 0.0F;
  // the facet's slope's density per unit of slope, then per steradian of its normal (1 / cos^3 from the
  // slopes' plane to the sphere), then the mirror's: 1 / (4 v.h)
  const float cos2   = cosH * cosH;
  const float tan2   = (1.0F - cos2) / cos2;
  const float slopes = exp(-tan2 / (2.0F * variance)) / (2.0F * kSeaPi * variance);
  return waterFresnel(vh, n1, n2) * slopes / (cos2 * cosH) / (4.0F * vh);
}

// ---- the waves: the ground's water's (ground_water.h), laid larger and moving by the planet's clock

/// How many times as long as a pond's swell the sea's is (its steepness the same)
static const float kSeaSwellScale = 4.0F;
/// ... and how fast its time runs for that: one over the square root of the scale (seaWavesAt)
static const float kSeaSwellTime = 0.5F;
/// A lake's or a river's swell against the sea's
static const float kSeaInlandWaves = 0.25F;
/// The waves' way with no wind said: the ground's water's
static const float kSeaCalmHeading = kGroundSwellWind;

/// The water's moment, seconds (0 in a calm: the water stands still), and where its waves go: radians
/// round from +x toward +z, and that way as a vector
static float  g_seaTime    = 0.0F;
static float  g_seaHeading = kSeaCalmHeading;
static float2 g_seaWay     = float2(0.867819F, 0.496880F);

/// The frame's moment and the wind's way, for all that follows (once, where a shader starts)
inline void seaWaterMotion(float seconds, float heading) {
  g_seaTime    = seconds;
  g_seaHeading = heading;
  g_seaWay     = float2(cos(heading), sin(heading));
}

/// The planet's water's motion as the ground's water takes it, its time run `timeScale` times as fast
inline GroundMotion seaMotion(float timeScale) {
  GroundMotion m = {};
  m.time         = g_seaTime * timeScale;
  m.heading      = g_seaHeading;
  m.way          = g_seaWay;
  return m;
}

/// A water surface's slope at a point, as a footprint sees it: the ground's water's
typedef GroundSlope SeaSlope;

/// The ripples at `xz`, for a footprint `footprint` metres wide (groundRipplesAt), as the planet's clock
/// moves them
inline SeaSlope seaRipplesAt(float2 xz, float footprint, float ripples) {
  return groundRipplesAt(seaMotion(1.0F), xz, footprint, ripples);
}

/// The swell at `xz`, for a footprint `footprint` metres wide (groundWavesAt's slope): `timeScale`, how fast
/// its time runs, for a swell laid out larger than life
inline SeaSlope seaSwellAt(float2 xz, float footprint, float waves, float timeScale) {
  return groundWavesAt(seaMotion(timeScale), xz, footprint, waves).slope;
}

// ---- the sphere

/// A planet's water at one level: its sea, or a lake or a river as the sea's sphere grown to its level
struct Sea {
  float3 top;      ///< the point of its surface straight up (+y) from its centre, world space
  float  radius;   ///< metres
  float  waves;    ///< its swell, 0 still to 1
  float  ripples;  ///< the ripples on it, 0 to 1
};

/// Whether a planet stands, with its sea
inline bool worldHasSea(GpuWorld world) {
  return world.seaTop.w > 0.0F;
}

/// The planet's water that stands `level` metres over its sea: the sea itself at 0, inland water above
inline Sea worldSeaAt(GpuWorld world, float level) {
  Sea sea;
  sea.top     = float3(world.seaTop.x, world.seaTop.y, world.seaTop.z);
  sea.radius  = world.seaTop.w;
  sea.waves   = world.sea.x;
  sea.ripples = world.sea.y;
  if(level > 0.0F) {
    sea.top.y += level;
    sea.radius += level;
    sea.waves *= kSeaInlandWaves;
  }
  return sea;
}

/// `pos` from the sea's centre
inline float3 seaFromCentre(Sea sea, float3 pos) {
  const float3 q = pos - sea.top;
  return float3(q.x, q.y + sea.radius, q.z);
}

/// The planet's vertical at `pos`
inline float3 seaUp(Sea sea, float3 pos) {
  return normalize(seaFromCentre(sea, pos));
}

/// The square of `pos`'s distance from the centre less the radius's: 2 R h + h^2 at a height h over the
/// sea, negative under it. From `top`, so that near it nothing large is taken from something large.
inline float seaOver(Sea sea, float3 pos) {
  const float3 q = pos - sea.top;
  return dot(q, q) + 2.0F * sea.radius * q.y;
}

/// How high `pos` is over the sea
inline float seaHeight(Sea sea, float3 pos) {
  const float over = seaOver(sea, pos);
  return over / (sqrt(max(over + sea.radius * sea.radius, 0.0F)) + sea.radius);
}

/// Whether `pos` is under the sea's surface
inline bool seaUnder(Sea sea, float3 pos) {
  return seaOver(sea, pos) < 0.0F;
}

/// The waves at a point of the sea's surface, as a footprint sees them
struct SeaWaves {
  float3 slope;     ///< the waves' gradient over the sphere, world axes: the swell's and the ripples'
  float  variance;  ///< per axis: what the footprints average out, for the roughness
};

/// The waves at `pos` (on the sphere or near it): the swell for a footprint `footprint` metres wide, the
/// ripples for one of `rippleFootprint`. Each axis's plane of waves counts by how squarely the sphere faces
/// it, from none at 60 degrees off: y's first, which round the top is the only one.
inline SeaWaves seaWavesAt(Sea sea, float3 pos, float footprint, float waves, float rippleFootprint, float ripples) {
  SeaWaves w;
  w.slope    = float3(0.0F, 0.0F, 0.0F);
  w.variance = 0.0F;
  if(waves <= 0.0F && ripples <= 0.0F)
    return w;
  const float3 r     = seaFromCentre(sea, pos);
  const float3 n     = normalize(r);
  const float  bx    = max(abs(n.x) - 0.5F, 0.0F);
  const float  by    = max(abs(n.y) - 0.5F, 0.0F);
  const float  bz    = max(abs(n.z) - 0.5F, 0.0F);
  const float  total = bx * bx + by * by + bz * bz;  // never 0: one of them is 0.077 at least
  FV_SEA_LOOP
  for(int plane = 0; plane < 3; ++plane) {
    const float b = plane == 0 ? by : (plane == 1 ? bx : bz);
    if(b <= 0.0F)
      continue;
    // the plane's axes in the world, and the point on it
    const float3   x       = plane == 1 ? float3(0.0F, 1.0F, 0.0F) : float3(1.0F, 0.0F, 0.0F);
    const float3   z       = plane == 2 ? float3(0.0F, 1.0F, 0.0F) : float3(0.0F, 0.0F, 1.0F);
    const float2   q       = float2(dot(r, x), dot(r, z));
    const SeaSlope swell   = seaSwellAt(q / kSeaSwellScale, footprint / kSeaSwellScale, waves, kSeaSwellTime);
    const SeaSlope rippled = seaRipplesAt(q, rippleFootprint, ripples);
    const float    k       = b * b / total;
    w.slope += k * (x * (swell.slope.x + rippled.slope.x) + z * (swell.slope.y + rippled.slope.y));
    w.variance += k * (swell.variance + rippled.variance);
  }
  // a plane's slope lies in the plane: what the sphere's surface has of it
  w.slope -= n * dot(n, w.slope);
  return w;
}

/// The sea's surface as a ray's shading meets it at `pos`: its normal, up, tilted by the waves a footprint
/// `footprint` metres wide sees, and what that footprint averages out of them
struct SeaSurface {
  float3 up;        ///< the waves' normal
  float  variance;  ///< per axis
};

inline SeaSurface seaSurfaceAt(Sea sea, float3 pos, float footprint) {
  const SeaWaves w = seaWavesAt(sea, pos, footprint, sea.waves, footprint, sea.ripples);
  SeaSurface     s;
  s.up       = normalize(seaUp(sea, pos) - w.slope);
  s.variance = w.variance;
  return s;
}

/// Where a ray meets the sea's surface, and which side of it the ray starts on
struct SeaCrossing {
  float t;          ///< along the ray; negative: it meets no water
  bool  fromAbove;  ///< it comes down onto the water from the air
  bool  under;      ///< it starts under the surface
};

/// Where a ray first meets the sea's surface between 0 and tMax
inline SeaCrossing seaCrossing(Sea sea, float3 origin, float3 direction, float tMax) {
  SeaCrossing  c;
  const float3 q = origin - sea.top;
  // seaOver along the ray is t^2 + 2 B t + C
  const float B      = dot(q, direction) + sea.radius * direction.y;
  const float C      = dot(q, q) + 2.0F * sea.radius * q.y;
  c.t                = -1.0F;
  c.under            = C < 0.0F;
  c.fromAbove        = !c.under;
  const float inside = B * B - C;
  if(inside < 0.0F)
    return c;  // past the planet
  // the farther root, and the nearer from the product of the two, so that a ray coming straight down keeps
  // its precision
  const float outward = -(B + (B < 0.0F ? -1.0F : 1.0F) * sqrt(inside));
  const float other   = outward != 0.0F ? C / outward : 0.0F;
  // from the air the first of the two, from the water the one ahead
  const float t = c.under ? max(outward, other) : min(outward, other);
  if(t > 0.0F && t < tMax)
    c.t = t;
  return c;
}

/// The surface as light coming down to a depth sees it: the octaves too small to follow that far left out
struct SeaCausticReach {
  float waves, ripples;       ///< amounts
  float swellOut, rippleOut;  ///< footprints, metres
};

/// Light from `toLight` (x and z along the surface, y up), coming in through the surface at `p`, a point of
/// the plane that touches the sea at `over`: where it lands `depth` under that plane, along x and z from
/// `over`
inline float2 seaLanding(Sea sea, float3 over, float3 x, float3 z, float3 p, float3 toLight, float depth, SeaCausticReach reach) {
  const SeaWaves w    = seaWavesAt(sea, p, reach.swellOut, reach.waves, reach.rippleOut, reach.ripples);
  const float3   bent = waterRefractIn(-toLight, normalize(float3(-dot(w.slope, x), 1.0F, -dot(w.slope, z))));
  const float3   from = p - over;
  return float2(dot(from, x), dot(from, z)) + float2(bent.x, bent.z) * (depth / max(-bent.y, 1e-4F));
}

/// How much more light from `toLight`, above the sea, reaches `origin` under it than a still sea would let
/// through: the waves focus it under a crest and spread it under a trough, the sea floor's caustics. The
/// light that lands at `origin` came in where the surface bends it there, found by steps towards that
/// landing; its brightness is the inverse of how a patch of the surface grows on its way down (the
/// landing's Jacobian), the steps taken as the floats took them.
inline float seaCaustic(Sea sea, float3 origin, float3 toLight) {
  if(sea.waves <= 0.0F && sea.ripples <= 0.0F)
    return 1.0F;
  const float3    up    = seaUp(sea, origin);
  const float3    x     = normalize(cross(abs(up.y) < 0.9F ? float3(0.0F, 1.0F, 0.0F) : float3(1.0F, 0.0F, 0.0F), up));
  const float3    z     = cross(up, x);
  const float     depth = max(-seaHeight(sea, origin), 0.0F);
  const float3    light = float3(dot(toLight, x), dot(toLight, up), dot(toLight, z));
  const float3    still = waterRefractIn(-light, float3(0.0F, 1.0F, 0.0F));
  const float     path  = depth / max(-still.y, 1e-4F);
  SeaCausticReach reach;
  reach.waves     = sea.waves;
  reach.ripples   = sea.ripples;
  reach.swellOut  = kGroundCausticSwellReach * sea.waves * path;
  reach.rippleOut = kGroundCausticRippleReach * sea.ripples * path;
  // so deep that every octave has spread its light: the still sea's
  if((sea.waves <= 0.0F || reach.swellOut >= 0.5F * kSeaSwellScale * kGroundSwellLength[0])
     && (sea.ripples <= 0.0F || reach.rippleOut >= 0.5F * kGroundRippleScale))
    return 1.0F;
  const float3 over   = origin + up * depth;
  float3       entry  = over - (x * still.x + z * still.z) * path;
  float3       alongX = entry;
  float3       alongZ = entry;
  float2       at     = float2(0.0F, 0.0F);
  float2       dx     = float2(0.0F, 0.0F);
  float2       dz     = float2(0.0F, 0.0F);
  // one place asks where light lands: three steps towards the place it comes in to land at `origin`, the
  // landing there, and the landings a step off along x and along z
  FV_SEA_LOOP
  for(int i = 0; i < 6; ++i) {
    const float3 p   = i < 4 ? entry : (i == 4 ? alongX : alongZ);
    const float2 off = seaLanding(sea, over, x, z, p, light, depth, reach);
    if(i < 3)
      entry -= x * off.x + z * off.y;
    else if(i == 3) {
      at = off;
      // a millimetre, or a few of the floats' own steps where those are larger
      const float h = max(1e-3F, 4e-7F * (abs(entry.x) + abs(entry.y) + abs(entry.z)));
      alongX        = entry + x * h;
      alongZ        = entry + z * h;
    } else if(i == 4)
      dx = off - at;
    else
      dz = off - at;
  }
  const float2 sx      = float2(dot(alongX - entry, x), dot(alongX - entry, z));
  const float2 sz      = float2(dot(alongZ - entry, x), dot(alongZ - entry, z));
  const float  stepped = abs(sx.x * sz.y - sx.y * sz.x);
  if(!(stepped > 0.0F))
    return 1.0F;
  const float det = abs(dx.x * dz.y - dx.y * dz.x) / stepped;
  return 1.0F / max(det, 1.0F / kGroundCausticMost);
}

/// What a shadow ray keeps of its light through the sea: its Fresnel share where it crosses the surface,
/// which it does straight, what the water takes along the part of it under the surface, and from under it
/// to a light above, the caustic there
inline float3 seaShadowTransmittance(Sea sea, float3 origin, float3 direction, float tMax) {
  const float3 clear = float3(1.0F, 1.0F, 1.0F);
  const float3 r     = seaFromCentre(sea, origin);
  // over the sea and not going down, as most shadow rays are: in the air all the way
  if(seaOver(sea, origin) >= 0.0F && dot(direction, r) >= 0.0F)
    return clear;
  const SeaCrossing crossing = seaCrossing(sea, origin, direction, tMax);
  if(!crossing.under && crossing.t < 0.0F)
    return clear;  // the ray stays in the air
  // how far the ray runs in the water: to the surface, or from it to the light; all of it when the light is
  // in the water too
  const float wet     = crossing.under ? (crossing.t >= 0.0F ? crossing.t : tMax) : tMax - crossing.t;
  float       through = 1.0F;
  float       focus   = 1.0F;
  if(crossing.t >= 0.0F) {
    through = 1.0F - waterFresnel(dot(direction, seaUp(sea, origin + direction * crossing.t)), 1.0F, kWaterIor);
    if(crossing.under)
      focus = seaCaustic(sea, origin, direction);
  }
  return through * focus * exp(-kSeaExtinction * min(wet, 1.0e6F));
}

/// What a ray met of the water (the path tracer's Hit::water): none, the sea's sphere, or a lake's or a
/// river's surface
static const uint32_t kHitNoWater = 0;
static const uint32_t kHitSea     = 1;
static const uint32_t kHitInland  = 2;

/// The water a path is in: its level over the sea, metres (0 the sea, more a lake's or a river's), or
/// kNoWorldWater in the air. Set where a path starts and where it crosses a surface of water; what a shadow
/// ray crosses, from where the path is.
static float g_pathWater = kNoWorldWater;

/// A face of an inland water mesh this far from level (the cosine to the planet's vertical) is a wall of
/// its skirt, not the water's surface
static const float kSeaInlandWall = 0.5F;

/// What a ray makes of a lake's or a river's mesh where it meets it
struct InlandHit {
  bool   fromAbove;  ///< it comes down onto the water
  bool   passed;     ///< no surface to this ray: it goes on
  float3 normal;     ///< the surface's, turned to the ray (when not passed)
};

/// A ray along `direction` meets the mesh of a planet's inland water at `pos`, on a face whose normal is
/// `faceNormal` (either way round), its path in water or not (`inWater`). The mesh is the water's surface,
/// but where the ray goes on: met from the side the path is on already; the end of a river's mesh under
/// the sea at its mouth, under the sea's own surface; and the walls under each quad's edges (its skirt,
/// against cracks between quads of two sizes) to a path in the water, which to one in the air are the
/// surface seen down a crack.
inline InlandHit worldInlandHit(Sea sea, float3 pos, float3 direction, float3 faceNormal, bool inWater) {
  InlandHit    h;
  const float3 up   = seaUp(sea, pos);
  const bool   wall = abs(dot(faceNormal, up)) < kSeaInlandWall;
  h.fromAbove       = dot(direction, up) < 0.0F;
  h.passed          = inWater == h.fromAbove || (wall && inWater) || seaOver(sea, pos) < 0.0F;
  h.normal          = wall ? up : faceNormal;
  if(dot(h.normal, direction) > 0.0F)
    h.normal = -h.normal;
  return h;
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
