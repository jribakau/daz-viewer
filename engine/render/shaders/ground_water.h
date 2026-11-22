// The water on the ground and the body of water over it (the old renderer's ground.h.slang), as the path
// tracer meets them (weather_trace.h.slang). Read by the shaders and by C++ (render/tests/ground_water_test.cpp).
//
// Standing water and the damp round it come from one noise field over the floor in world space (metres)
// whose low ground fills first: the amount wets patches of the floor first and all of it by half; from 0.3
// puddles form, and they join until at 1 the floor is under a sheet of water, whose surface ripples. Taken
// where a ray meets the floor: no texture and no extra ray.
//
// The body of water (the ground's Water mode) is a surface `waterDepth` over the floor, its gentle waves a
// heightfield the rays meet (groundWaterCrossing), the ripples on them in its normal only. Under it light
// is absorbed as by pure water, the red first, so depth turns the floor and what stands in it cyan and then
// blue, and scattered as by pure seawater, so deep water glows blue in the sun. A path's ray refracts at the
// surface; a shadow ray crosses it straight, losing its Fresnel share, as through clear glass, and from
// under it takes the caustic the surface focuses there (groundWaterShadowTransmittance, groundWaterCaustic).
#ifndef FV_GROUND_WATER_H
#define FV_GROUND_WATER_H

#include "water_optics.h"

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
namespace fv::render::shaderio {
using float2 = glm::vec2;
using float3 = glm::vec3;
using int2   = glm::ivec2;
using uint2  = glm::uvec2;
using uint   = uint32_t;
using glm::dot;
using glm::normalize;
using std::abs;
using std::ceil;
using std::cos;
using std::exp;
using std::floor;
using std::log;
using std::sin;
using std::sqrt;
inline float gwMin(float a, float b) {
  return a < b ? a : b;
}
inline float gwMax(float a, float b) {
  return a > b ? a : b;
}
inline float gwSaturate(float x) {
  return gwMin(gwMax(x, 0.0F), 1.0F);
}
inline int gwClampInt(int x, int lo, int hi) {
  return x < lo ? lo : (x > hi ? hi : x);
}
#else
#define gwMin min
#define gwMax max
#define gwSaturate saturate
#define gwClampInt clamp
#endif

// --- the noise the water's field and its ripples are made of

/// The field's largest octave, metres: puddles about the size of a figure's stance
static const float kGroundPuddleScale = 1.2F;
/// The edges, as logistic widths in the field's logit (groundWaterAt): about 1.3 cm for the water's, 20 cm
/// for the damp's
static const float kGroundPuddleEdge = 0.012F;
static const float kGroundDampEdge   = 0.2F;
/// The ripples' longest wavelength, metres, and their RMS slope per axis at 1: a breeze over a sheltered
/// puddle
static const float kGroundRippleScale = 0.25F;
static const float kGroundRippleSlope = 0.05F;
/// How glossy damp ground gets, as perceptual roughness: water in its pores, no film on it
static const float kGroundDampRoughness = 0.35F;
/// groundNoise's value variance and its gradient's per axis, measured (the old renderer's test_ground.cpp)
static const float kGroundNoiseVariance      = 0.0311F;
static const float kGroundNoiseSlopeVariance = 0.26F;
/// groundNoise never leaves -1..1 (its gradients' components do not)
static const float kGroundNoiseBound = 1.0F;
/// Where an octave's footprint fades it out: kept whole to a quarter of its size, none from half
static const float kGroundKeptFrom = 2.0F;
static const float kGroundKeptFall = 4.0F;
/// Wet's amount from which there are puddles (scene::Ground::kPuddlesFrom)
static const float kGroundPuddlesFrom = 0.3F;
/// The field's logit from its height: the logistic's slope that matches a normal's CDF
static const float kGroundLogit = 1.702F;
/// A puddle's share under which its ripples aren't looked up
static const float kGroundLeastPuddle = 1e-3F;
/// The most an exponent a logistic edge takes is: past it, the cover is 0
static const float kGroundMostExponent = 80.0F;
/// The octaves' turn from one to the next (36.87 degrees, 3-4-5), so their lattices never line up
static const float kGroundTurnCos = 0.8F;
static const float kGroundTurnSin = 0.6F;
/// What each next octave of the field and of the ripples is, of the one before
static const float kGroundFieldShrink  = 0.5F;
static const float kGroundRippleShrink = 0.4F;
// pcg2d's (Jarzynski and Olano 2020)
static const uint  kGroundPcgMul    = 1664525u;
static const uint  kGroundPcgAdd    = 1013904223u;
static const float kGroundPcgToUnit = 2.0F / 4294967295.0F;

/// A lattice point's gradient, each component in [-1, 1]: pcg2d
inline float2 groundNoiseGradient(int2 cell) {
  uint2 v = uint2(uint(cell.x), uint(cell.y)) * kGroundPcgMul + kGroundPcgAdd;
  v.x += v.y * kGroundPcgMul;
  v.y += v.x * kGroundPcgMul;
  v.x ^= v.x >> 16u;
  v.y ^= v.y >> 16u;
  v.x += v.y * kGroundPcgMul;
  v.y += v.x * kGroundPcgMul;
  v.x ^= v.x >> 16u;
  v.y ^= v.y >> 16u;
  return float2(float(v.x), float(v.y)) * kGroundPcgToUnit - 1.0F;
}

/// Gradient noise at `p`, quintic, with its derivatives (Quilez): x the value, yz its gradient
inline float3 groundNoise(float2 p) {
  const float2 corner   = float2(floor(p.x), floor(p.y));
  const int2   cell     = int2(int(corner.x), int(corner.y));
  const float2 f        = p - corner;
  const float2 u        = f * f * f * (f * (f * 6.0F - 15.0F) + 10.0F);
  const float2 du       = 30.0F * f * f * (f * (f - 2.0F) + 1.0F);
  const float2 ga       = groundNoiseGradient(cell);
  const float2 gb       = groundNoiseGradient(cell + int2(1, 0));
  const float2 gc       = groundNoiseGradient(cell + int2(0, 1));
  const float2 gd       = groundNoiseGradient(cell + int2(1, 1));
  const float  va       = dot(ga, f);
  const float  vb       = dot(gb, f - float2(1.0F, 0.0F));
  const float  vc       = dot(gc, f - float2(0.0F, 1.0F));
  const float  vd       = dot(gd, f - float2(1.0F, 1.0F));
  const float  k        = va - vb - vc + vd;
  const float  value    = va + u.x * (vb - va) + u.y * (vc - va) + u.x * u.y * k;
  const float2 gradient = ga + u.x * (gb - ga) + u.y * (gc - ga) + u.x * u.y * (ga - gb - gc + gd)
                          + du * (float2(u.y, u.x) * k + float2(vb - va, vc - va));
  return float3(value, gradient.x, gradient.y);
}

/// How much of the ground at logit `z` the top `share` of the floor covers, with a logistic edge of width
/// `edge`: none at share 0, all at 1, and where the edge is as wide as the field `share` everywhere
inline float groundCover(float z, float share, float edge) {
  if(share <= 0.0F)
    return 0.0F;
  if(share >= 1.0F)
    return 1.0F;
  const float threshold = log((1.0F - share) / share);
  return 1.0F / (1.0F + exp(gwMin((threshold - z) / edge, kGroundMostExponent)));
}

/// How much of an octave `scale` across a footprint `footprint` wide keeps
inline float groundKept(float footprint, float scale) {
  return gwSaturate(kGroundKeptFrom - kGroundKeptFall * footprint / scale);
}

// --- the water in a wind: its waves travel at the speed their length gives them over deep water, the noise
// that roughens them drifts downwind, and the ripples drift as one field

static const float kGroundTwoPi   = 6.28318531F;
static const float kGroundGravity = 9.81F;
/// The waves' way with no wind said, radians from +x toward +z
static const float kGroundSwellWind = 0.52F;
/// How fast the ripples drift downwind, metres a second: all their octaves as one field
static const float kGroundRippleDrift = 0.6F;

/// The water's moment and the wind's way (PathWeather::waterTime, waterHeading): 0 in a calm, where the water
/// stands still; `way` the heading as a vector
struct GroundMotion {
  float  time;
  float  heading;
  float2 way;
};

inline GroundMotion groundMotion(float seconds, float heading) {
  GroundMotion m = {};
  m.time         = seconds;
  m.heading      = heading;
  m.way          = float2(cos(heading), sin(heading));
  return m;
}

/// How fast a wave `length` metres long travels over deep water, metres a second
inline float groundWaveSpeed(float length) {
  return sqrt(kGroundGravity * length / kGroundTwoPi);
}

/// How far the water's noise of an octave `scale` metres across has drifted, metres along x and z
inline float2 groundDrift(GroundMotion m, float scale) {
  return m.way * (groundWaveSpeed(2.0F * scale) * m.time);
}

/// A water surface's slope at a point, as a footprint sees it
struct GroundSlope {
  float2 slope;     // along x and z
  float  variance;  // per axis: the detail finer than the footprint, for the roughness
};

/// The ripples at `xz`, for a footprint `footprint` metres wide: three octaves of equal slope from
/// kGroundRippleScale down; an octave as fine as the footprint fades out of the slope into the variance
inline GroundSlope groundRipplesAt(GroundMotion m, float2 xz, float footprint, float ripples) {
  GroundSlope s = {};
  s.slope       = float2(0.0F, 0.0F);
  s.variance    = 0.0F;
  if(ripples <= 0.0F)
    return s;
  const float weight = ripples * kGroundRippleSlope / sqrt(3.0F * kGroundNoiseSlopeVariance);
  float2      axisX  = float2(1.0F, 0.0F);
  float2      axisZ  = float2(0.0F, 1.0F);
  float       scale  = kGroundRippleScale;
  for(int k = 0; k < 3; ++k) {
    const float  kept = groundKept(footprint, scale);
    const float2 at   = xz - m.way * (kGroundRippleDrift * m.time);
    const float2 q = float2(dot(axisX, at), dot(axisZ, at)) / scale + float2(-2.9F + 7.3F * float(k), 4.3F + 1.9F * float(k));
    const float3 n = groundNoise(q);
    s.slope += weight * kept * (axisX * n.y + axisZ * n.z);
    s.variance += weight * weight * kGroundNoiseSlopeVariance * (1.0F - kept * kept);
    const float2 turned = kGroundTurnCos * axisX - kGroundTurnSin * axisZ;
    axisZ               = kGroundTurnSin * axisX + kGroundTurnCos * axisZ;
    axisX               = turned;
    scale *= kGroundRippleShrink;
  }
  return s;
}

struct GroundWater {
  float  damp;           // 0..1: the ground wet, darker (groundWetAlbedo) and glossier
  float  puddle;         // 0..1: under standing water, smooth but for its ripples
  float2 slope;          // the water surface's slope along x and z, from its ripples
  float  slopeVariance;  // per axis: the ripples finer than the footprint, for the roughness
};

/// The water at `xz` on the ground, for a ray footprint `footprint` metres wide. An octave of the field or
/// the ripples as fine as the footprint fades out: the field's widens the edges, the ripples' goes into
/// slopeVariance, so a far floor averages instead of aliasing.
inline GroundWater groundWaterAt(GroundMotion m, float2 xz, float footprint, float amount, float ripples) {
  GroundWater water   = {};
  water.damp          = 0.0F;
  water.puddle        = 0.0F;
  water.slope         = float2(0.0F, 0.0F);
  water.slopeVariance = 0.0F;
  if(amount <= 0.0F)
    return water;
  // four octaves, each half as large and turned, so their lattices never line up
  float2 axisX  = float2(1.0F, 0.0F);
  float2 axisZ  = float2(0.0F, 1.0F);
  float  height = 0.0F;
  float  lost   = 0.0F;  // the variance of the octaves the footprint covers
  float  total  = 0.0F;
  float  scale  = kGroundPuddleScale;
  float  weight = 1.0F;
  for(int k = 0; k < 4; ++k) {
    const float kept = groundKept(footprint, scale);
    const float2 q = float2(dot(axisX, xz), dot(axisZ, xz)) / scale + float2(0.37F + 5.1F * float(k), 0.71F - 3.3F * float(k));
    height += weight * kept * groundNoise(q).x;
    lost += weight * weight * (1.0F - kept * kept);
    total += weight * weight;
    const float2 turned = kGroundTurnCos * axisX - kGroundTurnSin * axisZ;
    axisZ               = kGroundTurnSin * axisX + kGroundTurnCos * axisZ;
    axisX               = turned;
    scale *= kGroundFieldShrink;
    weight *= kGroundFieldShrink;
  }
  // the field is about normal and the logistic about its CDF, so its logit is uniform over the floor: a
  // share of the floor is a threshold on it; what the footprint averaged out an uncertainty on the edge
  const float z    = kGroundLogit * height / sqrt(total * kGroundNoiseVariance);
  const float blur = lost / total;
  water.damp       = groundCover(z, gwSaturate(2.0F * amount), sqrt(kGroundDampEdge * kGroundDampEdge + blur));
  water.puddle     = groundCover(z, gwSaturate((amount - kGroundPuddlesFrom) / (1.0F - kGroundPuddlesFrom)),
                                 sqrt(kGroundPuddleEdge * kGroundPuddleEdge + blur));
  water.damp       = gwMax(water.damp, water.puddle);
  if(water.puddle < kGroundLeastPuddle)
    return water;
  const GroundSlope rippled = groundRipplesAt(m, xz, footprint, ripples);
  water.slope               = rippled.slope * water.puddle;
  water.slopeVariance       = rippled.variance;
  return water;
}

// --- a body of water over the ground

/// Seawater's phase function, per steradian: the molecules', (1 + 0.835 cos^2) normalised (Morel 1974)
inline float groundWaterPhase(float cosTheta) {
  return 0.06225F * (1.0F + 0.835F * cosTheta * cosTheta);
}

/// The swell at Waves 1: four trains of one steepness (their slope's amplitude) going the wind's way, each
/// with its wavelength (metres), heading off the wind (radians) and phase; and two octaves of noise,
/// kGroundSwellNoise metres across and as high as kGroundSwellNoiseHeight times steepness times that, that
/// keep the trains from looking ruled. About 6 cm from trough to crest at most, RMS slope 0.06.
static const float kGroundSwellSteepness   = 0.04F;
static const float kGroundSwellLength[4]   = {3.1F, 1.9F, 1.3F, 0.83F};
static const float kGroundSwellHeading[4]  = {0.0F, 0.4F, -0.55F, 0.82F};
static const float kGroundSwellPhase[4]    = {0.0F, 1.7F, 4.1F, 2.6F};
static const float kGroundSwellNoise[2]    = {1.1F, 0.45F};
static const float kGroundSwellNoiseHeight = 0.35F;
/// The waves in shallow water keep every trough this share of the depth off the floor
static const float kGroundTroughClearance = 0.8F;

struct GroundWaves {
  float       height;  // above the water's level, with every train and octave
  GroundSlope slope;   // as the footprint sees it
};

/// The swell at `xz`, for a footprint `footprint` metres wide: a train or octave as fine as the footprint
/// fades out of the slope into its variance; the height keeps them all, the surface the rays meet
inline GroundWaves groundWavesAt(GroundMotion m, float2 xz, float footprint, float waves) {
  GroundWaves w    = {};
  w.height         = 0.0F;
  w.slope.slope    = float2(0.0F, 0.0F);
  w.slope.variance = 0.0F;
  if(waves <= 0.0F)
    return w;
  const float steepness = kGroundSwellSteepness * waves;
  for(int i = 0; i < 4; ++i) {
    const float  heading = m.heading + kGroundSwellHeading[i];
    const float2 dir     = float2(cos(heading), sin(heading));
    const float  k       = kGroundTwoPi / kGroundSwellLength[i];
    const float  phase   = k * dot(dir, xz) + kGroundSwellPhase[i] - sqrt(kGroundGravity * k) * m.time;
    const float  kept    = groundKept(footprint, kGroundSwellLength[i]);
    w.height += steepness / k * sin(phase);
    w.slope.slope += kept * steepness * cos(phase) * dir;
    // a train's slope varies along its heading only: half its square there, a quarter per axis
    w.slope.variance += (1.0F - kept * kept) * 0.25F * steepness * steepness;
  }
  for(int j = 0; j < 2; ++j) {
    const float  scale  = kGroundSwellNoise[j];
    const float  height = kGroundSwellNoiseHeight * steepness * scale;
    const float3 n =
        groundNoise((xz - groundDrift(m, scale)) / scale + float2(11.3F + 6.1F * float(j), -5.7F + 2.3F * float(j)));
    const float kept = groundKept(footprint, scale);
    w.height += height * n.x;
    w.slope.slope += kept * height / scale * float2(n.y, n.z);
    w.slope.variance += (1.0F - kept * kept) * (height / scale) * (height / scale) * kGroundNoiseSlopeVariance;
  }
  return w;
}

/// How far the waves reach above and below the level: all their crests at once, which bounds them
inline float groundWaveBound(float waves) {
  const float steepness = kGroundSwellSteepness * gwMax(waves, 0.0F);
  float       bound     = 0.0F;
  for(int i = 0; i < 4; ++i)
    bound += steepness * kGroundSwellLength[i] / kGroundTwoPi;
  for(int j = 0; j < 2; ++j)
    bound += kGroundNoiseBound * kGroundSwellNoiseHeight * steepness * kGroundSwellNoise[j];
  return bound;
}

/// The waves the water has: those asked for, but in shallow water no higher than keeps every trough a fifth
/// of the depth off the floor
inline float groundWaterWaves(float waves, float depth) {
  return gwMin(waves, kGroundTroughClearance * depth / groundWaveBound(1.0F));
}

struct GroundWaterCrossing {
  float t;          // along the ray; negative: it meets no water
  bool  fromAbove;  // it comes down onto the water from the air
};

/// The ray's height above the water's surface at t
inline float groundHeightAboveWater(GroundMotion m, float3 origin, float3 direction, float t, float level, float waves) {
  return origin.y + t * direction.y - level
         - groundWavesAt(m, float2(origin.x + t * direction.x, origin.z + t * direction.z), 0.0F, waves).height;
}

/// A ray this close to level never meets the water
static const float kGroundWaterGrazing = 1e-6F;
/// A still surface's band is a hair thick, so a flat level brackets like a wavy one
static const float kGroundWaterBand = 1e-4F;
/// The crossing's search: steps across the water no longer than this (a third of its shortest swell), at
/// most kGroundWaterSteps of them, then the Illinois false position for kGroundWaterRefines rounds, done
/// within kGroundWaterClose of the surface
static const float kGroundWaterStep    = 0.15F;
static const int   kGroundWaterSteps   = 8;
static const int   kGroundWaterRefines = 10;
static const float kGroundWaterClose   = 1e-6F;

/// Where a ray first meets the water surface, the heightfield over `level`, between 0 and tMax: in the band
/// the waves keep to, stepped across for its first change of side and closed by the Illinois false position
inline GroundWaterCrossing groundWaterCrossing(GroundMotion m, float3 origin, float3 direction, float tMax, float level, float waves) {
  GroundWaterCrossing c = {};
  c.t                   = -1.0F;
  c.fromAbove           = false;
  if(abs(direction.y) < kGroundWaterGrazing)
    return c;
  const float bound   = groundWaveBound(waves) + kGroundWaterBand;
  const float tTop    = (level + bound - origin.y) / direction.y;
  const float tBottom = (level - bound - origin.y) / direction.y;
  float       ta      = gwMax(0.0F, gwMin(tTop, tBottom));
  float       tb      = gwMin(tMax, gwMax(tTop, tBottom));
  if(!(ta < tb))
    return c;
  float       fa    = groundHeightAboveWater(m, origin, direction, ta, level, waves);
  float       fb    = fa;
  const float span  = (tb - ta) * sqrt(direction.x * direction.x + direction.z * direction.z);
  const int   steps = gwClampInt(int(ceil(span / kGroundWaterStep)), 1, kGroundWaterSteps);
  const float end   = tb;
  bool        found = false;
  for(int s = 1; s <= steps && !found; ++s) {
    const float t = s == steps ? end : ta + (end - ta) * float(s) / float(steps);
    const float f = groundHeightAboveWater(m, origin, direction, t, level, waves);
    if((f > 0.0F) != (fa > 0.0F)) {
      tb    = t;
      fb    = f;
      found = true;
    } else {
      ta = t;
      fa = f;
    }
  }
  if(!found)
    return c;
  c.fromAbove = fa > 0.0F;
  int   side  = 0;
  float t     = ta;
  for(int i = 0; i < kGroundWaterRefines; ++i) {
    t             = (ta * fb - tb * fa) / (fb - fa);
    const float f = groundHeightAboveWater(m, origin, direction, t, level, waves);
    if(abs(f) < kGroundWaterClose)
      break;
    if((f > 0.0F) == (fb > 0.0F)) {
      tb = t;
      fb = f;
      if(side == -1)
        fa *= 0.5F;
      side = -1;
    } else {
      ta = t;
      fa = f;
      if(side == 1)
        fb *= 0.5F;
      side = 1;
    }
  }
  c.t = t;
  return c;
}

/// The share of light the water's surface reflects, unpolarised, for light meeting it from the air at
/// `cosTheta` to its normal (or leaving it into the air there: the same share)
inline float groundWaterFresnel(float cosTheta) {
  const float cosI  = gwSaturate(cosTheta);
  const float eta   = kWaterIor;
  const float sinT2 = (1.0F - cosI * cosI) / (eta * eta);
  const float cosT  = sqrt(gwMax(1.0F - sinT2, 0.0F));
  if(cosI + eta * cosT <= 0.0F)
    return 1.0F;
  const float rs = (cosI - eta * cosT) / (cosI + eta * cosT);
  const float rp = (eta * cosI - cosT) / (eta * cosI + cosT);
  return 0.5F * (rs * rs + rp * rp);
}

/// The most a caustic brightens the light: where the surface focuses it to a line the brightness has no
/// bound for light from one direction; in nature the sun's width and the water's depth spread the line
static const float kGroundCausticMost = 8.0F;
/// How deep light goes before an octave of the ripples (or the swell's noise) focuses it, over the octave's
/// size, per unit of the ripples (waves): an octave as small as this times the depth the light has come down
/// is left out of the bending, so the landing never folds over at Waves and Ripples 1 (the old renderer's)
static const float kGroundCausticRippleReach = 0.045F;
static const float kGroundCausticSwellReach  = 0.045F;
/// The caustic's landing: steps toward it from where still water would let the light in, and the step its
/// Jacobian is taken across, metres
static const int   kGroundCausticSteps = 3;
static const float kGroundCausticStep  = 1e-3F;
/// The least a bent ray's descent is taken as, so its landing stays finite
static const float kGroundLeastDescent = 1e-4F;

/// Light from the air going `down`, bent into the water through a surface of normal `n` (Snell; from the
/// air there is no total reflection)
inline float3 groundIntoWater(float3 down, float3 n) {
  const float eta   = 1.0F / kWaterIor;
  const float cosI  = gwMax(-dot(down, n), 0.0F);
  const float sin2T = eta * eta * (1.0F - cosI * cosI);
  return eta * down + (eta * cosI - sqrt(gwMax(1.0F - sin2T, 0.0F))) * n;
}

/// The surface as light coming down to a depth sees it: the octaves too small to follow that far left out
struct GroundCausticReach {
  float waves, ripples;       // amounts
  float swellOut, rippleOut;  // footprints, metres
};

/// Where light from `toLight`, coming in through the surface over `xz`, lands at height `y` under it: bent
/// there by the swell's and the ripples' slope together, but for the octaves `reach` leaves out
inline float2 groundWaterLanding(GroundMotion m, float2 xz, float3 toLight, float y, float level, GroundCausticReach reach) {
  const GroundWaves w     = groundWavesAt(m, xz, reach.swellOut, reach.waves);
  const float2      slope = w.slope.slope + groundRipplesAt(m, xz, reach.rippleOut, reach.ripples).slope;
  const float3      bent  = groundIntoWater(-toLight, normalize(float3(-slope.x, 1.0F, -slope.y)));
  return xz + float2(bent.x, bent.z) * ((level + w.height - y) / gwMax(-bent.y, kGroundLeastDescent));
}

/// How much more light from `toLight`, above the water, reaches `origin` under it than still water would
/// let through: the waves and ripples focus it under a crest and spread it under a trough, the floor's
/// caustics. Its brightness is the inverse of how a patch of the surface there grows on its way down: the
/// landing's Jacobian, taken across a millimetre.
inline float groundWaterCaustic(GroundMotion m, float3 origin, float3 toLight, float level, float waves, float ripples) {
  if(waves <= 0.0F && ripples <= 0.0F)
    return 1.0F;
  const float2 p     = float2(origin.x, origin.z);
  const float3 still = groundIntoWater(-toLight, float3(0.0F, 1.0F, 0.0F));
  // how far the light comes down through the water
  const float        path  = gwMax(level - origin.y, 0.0F) / gwMax(-still.y, kGroundLeastDescent);
  GroundCausticReach reach = {};
  reach.waves              = waves;
  reach.ripples            = ripples;
  reach.swellOut           = kGroundCausticSwellReach * waves * path;
  reach.rippleOut          = kGroundCausticRippleReach * ripples * path;
  float2 entry             = p - float2(still.x, still.z) * path;
  for(int i = 0; i < kGroundCausticSteps; ++i)
    entry += p - groundWaterLanding(m, entry, toLight, origin.y, level, reach);
  const float  h   = kGroundCausticStep;
  const float2 at  = groundWaterLanding(m, entry, toLight, origin.y, level, reach);
  const float2 dx  = (groundWaterLanding(m, entry + float2(h, 0.0F), toLight, origin.y, level, reach) - at) / h;
  const float2 dz  = (groundWaterLanding(m, entry + float2(0.0F, h), toLight, origin.y, level, reach) - at) / h;
  const float  det = abs(dx.x * dz.y - dx.y * dz.x);
  return 1.0F / gwMax(det, 1.0F / kGroundCausticMost);
}

/// Whether `pos` is under the water's surface over `level`, waves and all
inline bool groundUnderWater(GroundMotion m, float3 pos, float level, float waves) {
  return pos.y < level + groundWavesAt(m, float2(pos.x, pos.z), 0.0F, waves).height;
}

/// What a shadow ray keeps of its light through the water over `level`: its Fresnel share where it crosses
/// the surface, which it does straight, what the water absorbs along the part of it under the surface, and
/// from under the water to a light above, the caustic there. The share is the one light from the air meets
/// at the ray's angle to the level: it is that light, bent on the way in, that the ray stands for.
inline float3 groundWaterShadowTransmittance(GroundMotion m, float3 origin, float3 direction, float tMax, float level, float waves, float ripples) {
  const float3 clear = float3(1.0F, 1.0F, 1.0F);
  // over every crest and not going down, as most shadow rays are: in the air all the way
  if(origin.y > level + groundWaveBound(waves) && direction.y >= 0.0F)
    return clear;
  const bool                under    = groundUnderWater(m, origin, level, waves);
  const GroundWaterCrossing crossing = groundWaterCrossing(m, origin, direction, tMax, level, waves);
  if(!under && crossing.t < 0.0F)
    return clear;  // the ray stays in the air
  // how far the ray runs in the water: to the surface, or from it to the light; all of it when the light is
  // in the water too
  const float wet     = under ? (crossing.t >= 0.0F ? crossing.t : tMax) : tMax - crossing.t;
  const float through = crossing.t >= 0.0F ? 1.0F - groundWaterFresnel(abs(direction.y)) : 1.0F;
  const float focus =
      under && crossing.t >= 0.0F && direction.y > 0.0F ? groundWaterCaustic(m, origin, direction, level, waves, ripples) : 1.0F;
#ifdef __cplusplus
  return through * focus * glm::exp(-kWaterExtinction * wet);
#else
  return through * focus * exp(-kWaterExtinction * wet);
#endif
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#else
#undef gwMin
#undef gwMax
#undef gwSaturate
#undef gwClampInt
#endif
#endif
