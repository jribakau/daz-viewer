// Rain in the air (the old renderer's rain.h.slang): how many drops a rain of a given rate holds, how big
// they are, how fast they fall, where each one is, where it lands and the rings it leaves on standing water.
// Read by the rain pass (rain.slang, render/rain_pass.*), the path tracer (weather_trace.h.slang) and C++
// (render/tests/rain_test.cpp).
//
// The drops live in cells a metre across, in coordinates sheared along the way the wind blows them
// (`shear`), so a drop keeps its cell as it falls: each cell's drops fall through it and come in again at
// its top, at the speed their size gives them. The cells are the world's, so the rain stands still in it
// when the camera turns.
#ifndef FV_RAIN_H
#define FV_RAIN_H

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
namespace fv::render::shaderio {
using float2 = glm::vec2;
using float3 = glm::vec3;
using int2   = glm::ivec2;
using int3   = glm::ivec3;
using uint   = uint32_t;
using glm::dot;
using glm::length;
using glm::normalize;
using std::cos;
using std::exp;
using std::floor;
using std::log;
using std::pow;
using std::sin;
using std::sqrt;
inline float rainMin(float a, float b) {
  return a < b ? a : b;
}
inline float rainMax(float a, float b) {
  return a > b ? a : b;
}
inline float rainClamp(float x, float lo, float hi) {
  return rainMin(rainMax(x, lo), hi);
}
#else
#define rainMin min
#define rainMax max
#define rainClamp clamp
#endif

/// Marshall and Palmer's drop sizes (1948): N(D) = N0 exp(-L D) drops a cubic metre a millimetre of
/// diameter, L = 4.1 R^-0.21 for a rate R in mm/h. With Atlas's fall speeds below they give back the rate
/// within a fifth from drizzle to a downpour (render/tests/rain_test.cpp).
static const float kRainN0         = 8000.0F;
static const float kRainSlopeScale = 4.1F;
static const float kRainSlopePower = -0.21F;
/// The least rate the slope is taken at, mm/h, so a rate of 0 stays finite
static const float kRainLeastRate = 1e-3F;
/// The drops drawn: from half a millimetre (smaller ones are a haze, not streaks) to six (larger ones break
/// up as they fall)
static const float kRainMinDiameter = 0.5F;
static const float kRainMaxDiameter = 6.0F;
/// The fall speed the cells are sheared by, m/s: a middling drop's (each drop's streak takes its own)
static const float kRainShearSpeed = 5.0F;
// Atlas, Srivastava and Sekhon's fall speed (1973): 9.65 - 10.3 e^(-0.6 D), at least a drizzle's
static const float kRainFallTop     = 9.65F;
static const float kRainFallDrop    = 10.3F;
static const float kRainFallRate    = 0.6F;
static const float kRainFallSlowest = 0.3F;
/// The least 1 - u a drop's size is drawn from, so its logarithm stays finite
static const float kRainLeastUniform = 1e-7F;
/// A drop seen against the sun: a water sphere's refraction without its diffraction peak, forward
/// scattering (Henyey and Greenstein's g)
static const float kRainSunAnisotropy = 0.8F;
static const float kRainFourPi        = 12.5663706F;
static const float kRainTwoPi         = 6.28318531F;
// the hash's multipliers (the old renderer's), and the 24 bits of a number in [0, 1)
static const uint  kRainHashX    = 73856093U;
static const uint  kRainHashY    = 19349663U;
static const uint  kRainHashZ    = 83492791U;
static const uint  kRainHashSeed = 2654435761U;
static const uint  kRainGolden   = 0x9E3779B9U;
static const float kRainUnit     = 1.0F / 16777216.0F;

/// L, per millimetre, for a rate in mm/h
inline float rainSlope(float rate) {
  return kRainSlopeScale * pow(rainMax(rate, kRainLeastRate), kRainSlopePower);
}

/// Drops a cubic metre at least `minDiameter` millimetres across
inline float rainDropsPerCubicMetre(float rate, float minDiameter) {
  const float slope = rainSlope(rate);
  return kRainN0 / slope * exp(-slope * minDiameter);
}

/// A drop's diameter, mm, for a uniform number `u` in [0, 1): the distribution above from
/// kRainMinDiameter, the largest cut at kRainMaxDiameter
inline float rainDropDiameter(float rate, float u) {
  return rainMin(kRainMinDiameter - log(rainMax(1.0F - u, kRainLeastUniform)) / rainSlope(rate), kRainMaxDiameter);
}

/// A drop's terminal speed, m/s, by its diameter in mm: 4 m/s at a millimetre, 8 at three, nearly 9.6 at
/// the largest
inline float rainFallSpeed(float diameter) {
  return rainMax(kRainFallTop - kRainFallDrop * exp(-kRainFallRate * diameter), kRainFallSlowest);
}

/// How far a drop drifts sideways for each metre it falls, with the wind `wind` (m/s, x and z): the cells'
/// shear
inline float2 rainShear(float2 wind) {
  return wind * (-1.0F / kRainShearSpeed);
}

/// A drop's light seen against collimated light (the sun's) at `cosTheta` between the light's way and the
/// way to the eye, per steradian: a drop backlit by the sun glows
inline float rainSunPhase(float cosTheta) {
  const float g     = kRainSunAnisotropy;
  const float denom = 1.0F + g * g - 2.0F * g * cosTheta;
  return (1.0F - g * g) / (kRainFourPi * denom * sqrt(denom));
}

/// Wellons' lowbias32
inline uint rainHash(uint x) {
  x ^= x >> 16u;
  x *= 0x7feb352du;
  x ^= x >> 15u;
  x *= 0x846ca68bu;
  x ^= x >> 16u;
  return x;
}

inline float rainUnit(uint x) {
  return float(rainHash(x) >> 8U) * kRainUnit;
}

struct RainDrop {
  float3 position;  // where it is at `time`, metres
  float  diameter;  // mm
  float  speed;     // its fall, m/s
  int    present;   // 0: the cell has fewer drops than its slots
};

/// Drop `index` of the cell `cell` (x and z along the sheared ground, y up; `cellSize` metres) at `time`
/// seconds: a cell has as many slots as its most drops, each a drop at `chance`
inline RainDrop rainDropAt(int3 cell, uint index, float cellSize, float2 shear, float time, float chance, uint seed, float rate) {
  const uint key =
      rainHash((uint(cell.x) * kRainHashX) ^ (uint(cell.y) * kRainHashY) ^ (uint(cell.z) * kRainHashZ) ^ (seed * kRainHashSeed))
      + index * kRainGolden;
  RainDrop d        = {};
  d.present         = rainUnit(key) < chance ? 1 : 0;
  d.diameter        = rainDropDiameter(rate, rainUnit(key + 1U));
  d.speed           = rainFallSpeed(d.diameter);
  const float hx    = (float(cell.x) + rainUnit(key + 2U)) * cellSize;
  const float hz    = (float(cell.z) + rainUnit(key + 3U)) * cellSize;
  float       share = rainUnit(key + 4U) - d.speed * time / cellSize;
  share -= floor(share);
  const float y = (float(cell.y) + share) * cellSize;
  d.position    = float3(hx + shear.x * y, y, hz + shear.y * y);
  return d;
}

/// The shelter map (rain.slang's rainShelter): a square of kRainShelterSize texels (25 cm each),
/// kRainShelterExtent metres across on the sheared ground round the camera, each the height of the first
/// surface a drop falling there meets (kRainShelterOpen for none)
static const int   kRainShelterSize   = 256;
static const float kRainShelterExtent = 64.0F;
static const float kRainShelterOpen   = -1e30F;

/// The texel of the shelter map at `h` on the sheared ground, or -1 off the map
inline int rainShelterTexelAt(float2 h, float2 centre) {
  const float2 uv = (h - centre) * (1.0F / kRainShelterExtent) + float2(0.5F, 0.5F);
  if(uv.x < 0.0F || uv.y < 0.0F || uv.x >= 1.0F || uv.y >= 1.0F)
    return -1;
  return int(uv.y * float(kRainShelterSize)) * kRainShelterSize + int(uv.x * float(kRainShelterSize));
}

/// ... and under `position`
inline int rainShelterTexel(float3 position, float2 shear, float2 centre) {
  return rainShelterTexelAt(float2(position.x - shear.x * position.y, position.z - shear.y * position.y), centre);
}

// --- where it lands

/// The rate a surface open to the rain is wet by within e's share, mm/h (the steady state, not how long it
/// has rained)
static const float kRainWetRate = 1.0F;
/// Puddles from a rate, mm/h, and all flat ground can hold from another
static const float kRainPuddlesFrom = 1.0F;
static const float kRainPuddlesFull = 10.0F;

/// How wet a surface open to the rain is at a rate (mm/h), 0 to 1: a drizzle 0.6, light rain 0.9
inline float rainWetness(float rate) {
  return rate > 0.0F ? 1.0F - exp(-rate / kRainWetRate) : 0.0F;
}

/// The share of the puddles flat ground can hold that it holds (groundWaterAt's): none in a drizzle, from
/// 1 mm/h up, all from 10
inline float rainPuddleShare(float rate) {
  return rainClamp((rate - kRainPuddlesFrom) / (kRainPuddlesFull - kRainPuddlesFrom), 0.0F, 1.0F);
}

/// How far out from a surface the shelter map is read, metres: past its texels, so a wall's own top doesn't
/// shelter its face
static const float kRainShelterOut = 0.3F;
/// A surface this far under the shelter's height, metres, is sheltered
static const float kRainShelterSlack = 0.02F;
// how much a surface takes by its facing: half on a wall, none facing down, more turned into the wind
static const float kRainFacingWall = 0.5F;
static const float kRainFacingGain = 1.5F;

/// How much of the rain reaches a surface at `position` facing `normal` (0 to 1): none under what the
/// shelter map (`hasShelter`; none: open everywhere) holds over it, a roof, a tree, a figure; none on what
/// faces down; half on a wall (what drift and splashes bring); more on a face turned into the wind
inline float rainFacing(float3 normal, float2 shear) {
  const float3 fall = normalize(float3(-shear.x, -1.0F, -shear.y));
  return rainClamp(kRainFacingWall - kRainFacingGain * dot(normal, fall), 0.0F, 1.0F);
}

/// Whether a surface at `position` facing `normal` is under what the shelter map holds there (`height`,
/// the map's at its texel; kRainShelterOpen off it)
inline bool rainSheltered(float3 position, float3 normal, float height) {
  const float3 out = position + normal * kRainShelterOut;
  return out.y < height - kRainShelterSlack;
}

// --- rings where it lands on standing water: a drop landing on still water sends out a ring of capillary
// waves, its front at their slowest speed, fading as it spreads and dying away within a second

static const float kRainRingSpeed      = 0.23F;   // m/s, the front's
static const float kRainRingWavelength = 0.017F;  // m
static const float kRainRingLife       = 0.8F;    // s a ring is drawn for
static const float kRainRingDecay      = 3.0F;    // per second, its height's
static const float kRainRingSlope      = 0.3F;    // a fresh ring's steepest slope
/// Rings are a cell's each, a ring a cell at a time; cells as wide as a ring reaches, so a point need look
/// at its own and the eight round it; kRainRingLayers grids over one another for the density
static const float kRainRingCell   = 0.15F;
static const int   kRainRingLayers = 4;
/// The impacts that leave a ring: drops a millimetre across and more
static const float kRainRingDrop = 1.0F;
// the layers' offsets from one another, in cells; the rings' hash's salt; a ring's packet's width in
// wavelengths; and the least distance from its centre a ring is drawn at, metres
static const float2 kRainRingOffset = float2(0.37F, 0.61F);
static const uint   kRainRingSalt   = 0x2c1b3c6dU;
static const float  kRainRingWidth  = 1.5F;
static const float  kRainRingCentre = 1e-5F;

/// Drops a square metre a second that leave a ring worth drawing (a millimetre across and more): the
/// distribution's above it, falling at its mean size's speed
inline float rainImpactRate(float rate) {
  if(rate <= 0.0F)
    return 0.0F;
  const float slope = rainSlope(rate);
  return kRainN0 / slope * exp(-slope * kRainRingDrop) * rainFallSpeed(kRainRingDrop + 1.0F / slope);
}

/// The rings at `xz` at `time` seconds, for a footprint `footprint` metres wide: the water surface's slope
/// along x and z, and the variance of the rings finer than the footprint (for the roughness). Each layer's
/// cells hold a ring at a time, at the chance that gives the rate's impacts.
inline float3 rainRingsAt(float2 xz, float footprint, float rate, float time) {
  float2      slope    = float2(0.0F, 0.0F);
  float       variance = 0.0F;
  const float impacts  = rainImpactRate(rate);
  if(impacts <= 0.0F)
    return float3(0.0F, 0.0F, 0.0F);
  const float chance = rainMin(impacts * kRainRingLife * kRainRingCell * kRainRingCell / float(kRainRingLayers), 1.0F);
  const float kept   = rainClamp(2.0F - 4.0F * footprint / kRainRingWavelength, 0.0F, 1.0F);
  for(int layer = 0; layer < kRainRingLayers; ++layer) {
    const float2 p    = xz / kRainRingCell + kRainRingOffset * float(layer);
    const float2 base = float2(floor(p.x), floor(p.y));
    for(int dz = -1; dz <= 1; ++dz)
      for(int dx = -1; dx <= 1; ++dx) {
        const int2 id = int2(int(base.x) + dx, int(base.y) + dz);
        const uint key =
            rainHash((uint(id.x) * kRainHashX) ^ (uint(id.y) * kRainHashY) ^ (uint(layer) * kRainHashZ) ^ kRainRingSalt);
        // the cell's rings come one after another, each at its own place, from its own phase
        const float t   = time / kRainRingLife + rainUnit(key);
        const float n   = floor(t);
        const uint  now = rainHash(key + uint(int(n)) * kRainGolden);
        if(rainUnit(now) >= chance)
          continue;
        const float  age    = (t - n) * kRainRingLife;
        const float2 centre = (float2(float(id.x), float(id.y)) + float2(rainUnit(now + 1U), rainUnit(now + 2U)))
                              - kRainRingOffset * float(layer);
        const float2 d      = xz - centre * kRainRingCell;
        const float  r      = length(d);
        if(r < kRainRingCentre)
          continue;
        const float x = r - kRainRingSpeed * age;
        // a packet of a wave and a half round the front, spreading and dying away; bigger drops ring harder
        const float width    = kRainRingWidth * kRainRingWavelength;
        const float envelope = exp(-(x * x) / (width * width)) * exp(-kRainRingDecay * age)
                               * sqrt(kRainRingWavelength / rainMax(r, kRainRingWavelength));
        const float strength = kRainRingSlope * (0.5F + 0.5F * rainUnit(now + 3U)) * envelope;
        slope += d / r * (strength * cos(kRainTwoPi * x / kRainRingWavelength) * kept);
        variance += 0.25F * strength * strength * (1.0F - kept * kept);
      }
  }
  return float3(slope.x, slope.y, variance);
}

// --- splashes where it lands: a drop that lands throws a few droplets up and out (its crown breaking up),
// a few centimetres, for a few hundredths of a second, at 1 to 2.2 m/s, 35 to 70 degrees up, a third to two
// thirds of a millimetre across; a cell's each on the sheared ground, a splash a slot at a time

static const float kRainSplashLife     = 0.08F;  // s
static const float kRainSplashCell     = 0.25F;  // m
static const int   kRainSplashCells    = 64;     // across the square round the camera
static const int   kRainSplashDroplets = 4;
static const float kRainHalfGravity    = 4.905F;  // m/s^2, half of g
static const uint  kRainSplashSalt     = 0x68e31da4U;
static const uint  kRainDropletSalt    = 0x85ebca6bU;

struct RainSplashDroplet {
  float3 velocity;  // m/s as it leaves
  float  diameter;  // mm
};

/// Droplet `k` of the splash keyed `key`
inline RainSplashDroplet rainSplashDroplet(uint key, uint k) {
  const uint        d     = rainHash(key + (k + 7U) * kRainDropletSalt);
  const float       turn  = kRainTwoPi * (float(k) + rainUnit(d)) / float(kRainSplashDroplets);
  const float       up    = 0.61F + 0.61F * rainUnit(d + 1U);  // 35 to 70 degrees
  const float       speed = 1.0F + 1.2F * rainUnit(d + 2U);
  RainSplashDroplet out   = {};
  out.velocity            = speed * float3(cos(up) * cos(turn), sin(up), cos(up) * sin(turn));
  out.diameter            = 0.33F + 0.34F * rainUnit(d + 3U);
  return out;
}

/// Where a droplet thrown at `velocity` from `impact` is `age` seconds after (falling as it flies)
inline float3 rainSplashAt(float3 impact, float3 velocity, float age) {
  return impact + velocity * age - float3(0.0F, kRainHalfGravity * age * age, 0.0F);
}

/// The light table (rain.slang's rainLight): what a drop shows, a cosine-weighted mean of the environment
/// round a direction, on a lat-long grid
static const int kRainLightWidth  = 32;
static const int kRainLightHeight = 16;

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#else
#undef rainMin
#undef rainMax
#undef rainClamp
#endif
#endif
