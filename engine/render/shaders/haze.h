// Haze (the old renderer's haze.h.slang): a thin medium in the air, lit by every light of the scene, on the
// camera's segment only (between the eye and what its ray meets, or the haze's edge where it meets
// nothing). Light from later bounces reaches the eye through that same segment, so the path's light is
// dimmed by its transmittance and the light the haze scatters toward the eye is added; light on its way to a
// surface, a mirror's or a window's view, is not hazed. The haze fills a sphere round the scene, its lights
// and the eye: a beam in front of the sky shows, and the sky is seen through as much haze as the scene holds.
//
// One scatter point a camera path, drawn half by the transmittance from where the ray enters the haze and
// half equiangularly toward a guide point (Kulla and Fajardo 2012): a point on a light drawn from somewhere
// on the segment. The mixture's density is the pdf, which keeps it unbiased whichever light the guide was.
// A still's point picks its light from several candidates by what each gives the eye, the phase function's
// share included (HazeReservoir). Uneven haze is thicker near the floor (exp(-height / H)) and patchy (1 +
// patches x a smooth noise), its height's part integrated exactly along a ray and a distance drawn by it
// exactly, its patches by four stratified lookups (HazeColumn). Read by the path tracer (weather_trace.h.slang)
// and by C++ (render/tests/haze_test.cpp).
#ifndef FV_HAZE_H
#define FV_HAZE_H

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
namespace fv::render::shaderio {
using float2 = glm::vec2;
using float3 = glm::vec3;
using uint   = uint32_t;
using glm::dot;
using glm::length;
using std::abs;
using std::atan2;
using std::exp;
using std::floor;
using std::log;
using std::sqrt;
using std::tan;
inline float hazeMin(float a, float b) {
  return a < b ? a : b;
}
inline float hazeMax(float a, float b) {
  return a > b ? a : b;
}
inline float hazeClamp(float x, float lo, float hi) {
  return hazeMin(hazeMax(x, lo), hi);
}
inline int hazeClampInt(int x, int lo, int hi) {
  return x < lo ? lo : (x > hi ? hi : x);
}
#else
#define hazeMin min
#define hazeMax max
#define hazeClamp clamp
#define hazeClampInt clamp
#endif

/// Koschmieder's: at the meteorological visibility a black object's contrast against the horizon falls to
/// 2%, so the extinction is -ln(0.02) over it
static const float kHazeKoschmieder = 3.912023F;
/// Below this x, 1 - e^-x and -ln(1 - x) are taken by their series, which keep their digits near 0 (within
/// 2e-8 there)
static const float kHazeSeriesBelow = 0.1F;
/// The share of scatter points drawn toward the guide, when there is one
static const float kHazeGuideShare = 0.5F;
/// The nearest a guide point is to the ray, metres: a light on the ray itself (a lamp looked straight at)
/// still has its angles
static const float kHazeNearestGuide = 1e-4F;
/// The camera's segment as the uneven haze is integrated over it: four strata of equal depth
static const int kHazeStrata = 4;
/// A ray this close to level over a length, in heights (|k| len / H), is taken as level: its height's
/// factor is all but constant along it
static const float kHazeLevel = 1e-4F;
/// Past this, a falling ray's depth is taken by its closed form: the series' argument would overflow
static const float kHazeFallingSeries = 1e4F;
/// What a value of 1 or more is clamped to, for a ray that never reaches the depth asked
static const float kHazeEndless = 1e30F;
// the noise's two octaves: their weights, the second's frequency and its offset (the old renderer's)
static const float kHazeFirstOctave  = 0.65F;
static const float kHazeSecondOctave = 0.35F;
static const float kHazeOctaveScale  = 2.03F;
// the lattice's hash's multipliers, and the scale of its 24 bits kept
static const uint  kHazeHashX = 0x8da6b343u;
static const uint  kHazeHashY = 0xd8163841u;
static const uint  kHazeHashZ = 0xcb1ab31fu;
static const float kHazeUnit  = 1.0F / 16777216.0F;

/// Wellons' lowbias32: a well-mixed 32-bit integer hash
inline uint hazeLowbias32(uint x) {
  x ^= x >> 16u;
  x *= 0x7feb352du;
  x ^= x >> 15u;
  x *= 0x846ca68bu;
  x ^= x >> 16u;
  return x;
}

/// The extinction per metre of a haze one sees `visibility` metres through; 0 for none
inline float hazeExtinctionFromVisibility(float visibility) {
  return visibility > 0.0F ? kHazeKoschmieder / visibility : 0.0F;
}

/// 1 - e^-x for x >= 0, without the cancellation near 0
inline float hazeOneMinusExp(float x) {
  if(x < kHazeSeriesBelow)
    return x * (1.0F - x * 0.5F * (1.0F - x * (1.0F / 3.0F) * (1.0F - x * 0.25F * (1.0F - x * 0.2F))));
  return 1.0F - exp(-x);
}

/// -ln(1 - z) for z in [0, 1), as carefully
inline float hazeMinusLogOneMinus(float z) {
  if(z < kHazeSeriesBelow)
    return z * (1.0F + z * (0.5F + z * (1.0F / 3.0F + z * (0.25F + z * (0.2F + z * (1.0F / 6.0F + z * (1.0F / 7.0F)))))));
  return -log(1.0F - z);
}

/// Henyey and Greenstein's phase function, per steradian, for light turned by an angle of cosine `cosTheta`
/// (1 straight on) with anisotropy `g`
inline float hazePhase(float cosTheta, float g) {
  const float denom = 1.0F + g * g - 2.0F * g * cosTheta;
  return (1.0F - g * g) / (4.0F * 3.14159265F * denom * sqrt(hazeMax(denom, 1e-12F)));
}

/// The stretch [x, y] of the ray o + t d (d unit), t in [0, tEnd], inside the sphere of centre c and radius
/// r; y <= x when it has none
inline float2 hazeSegment(float3 o, float3 d, float tEnd, float3 c, float r) {
  const float3 oc   = o - c;
  const float  b    = dot(oc, d);
  const float  disc = b * b - (dot(oc, oc) - r * r);
  if(!(disc > 0.0F))
    return float2(0.0F, 0.0F);
  const float root = sqrt(disc);
  return float2(hazeMax(-b - root, 0.0F), hazeMin(-b + root, tEnd));
}

/// How far a ray from x, inside that sphere, travels along d (unit) before it leaves the haze
inline float hazeExitDistance(float3 x, float3 d, float3 c, float r) {
  const float3 xc = x - c;
  const float  b  = dot(xc, d);
  return hazeMax(-b + sqrt(hazeMax(b * b - (dot(xc, xc) - r * r), 0.0F)), 0.0F);
}

/// The equiangular half: where on the ray the guide point is closest (delta, from o), how far from the ray
/// it is there (h), and the angles of the segment's ends as seen from the guide
struct HazeGuide {
  float delta;
  float h;
  float thetaA;
  float thetaB;
  bool  on;  // false: no guide (a light at infinity), every point by the transmittance
};

inline HazeGuide hazeGuide(float3 o, float3 d, float t0, float t1, float3 guidePoint, bool on) {
  HazeGuide g = {};
  g.delta     = dot(guidePoint - o, d);
  g.h         = hazeMax(length(guidePoint - (o + g.delta * d)), kHazeNearestGuide);
  g.thetaA    = atan2(t0 - g.delta, g.h);
  g.thetaB    = atan2(t1 - g.delta, g.h);
  g.on        = on && g.thetaB > g.thetaA;
  return g;
}

inline HazeGuide hazeNoGuide() {
  HazeGuide g = {};
  g.on        = false;
  g.delta     = 0.0F;
  g.h         = 1.0F;
  g.thetaA    = 0.0F;
  g.thetaB    = 0.0F;
  return g;
}

/// A distance on [t0, t1] drawn by the transmittance from t0, sigma the extinction
inline float hazeSampleTransmittance(float u, float sigma, float t0, float t1) {
  const float t = t0 + hazeMinusLogOneMinus(u * hazeOneMinusExp(sigma * (t1 - t0))) / sigma;
  return hazeClamp(t, t0, t1);
}

/// A distance on [t0, t1] drawn equiangularly toward the guide (g.on)
inline float hazeSampleEquiangular(float u, float t0, float t1, HazeGuide g) {
  return hazeClamp(g.delta + g.h * tan(g.thetaA + u * (g.thetaB - g.thetaA)), t0, t1);
}

/// The density hazeSampleEquiangular draws t with
inline float hazeEquiangularPdf(float t, HazeGuide g) {
  const float s = t - g.delta;
  return g.h / ((g.thetaB - g.thetaA) * (g.h * g.h + s * s));
}

/// The scatter point's distance: `choice` picks the half, `u` places it
inline float hazeSampleDistance(float u, float choice, float sigma, float t0, float t1, HazeGuide g) {
  if(g.on && choice < kHazeGuideShare)
    return hazeSampleEquiangular(u, t0, t1, g);
  return hazeSampleTransmittance(u, sigma, t0, t1);
}

/// The density hazeSampleDistance draws t with
inline float hazeDistancePdf(float t, float sigma, float t0, float t1, HazeGuide g) {
  const float byTransmittance = sigma * exp(-sigma * (t - t0)) / hazeOneMinusExp(sigma * (t1 - t0));
  if(!g.on)
    return byTransmittance;
  return (1.0F - kHazeGuideShare) * byTransmittance + kHazeGuideShare * hazeEquiangularPdf(t, g);
}

/// What a scatter point at t carries of the light it is lit by toward the eye, before the phase function:
/// the haze's scattering there (its albedo is 1, so the extinction), the transmittance back to where the
/// ray entered it, over the density t was drawn with. Drawn by the transmittance alone this is
/// 1 - e^(-sigma (t1 - t0)), what the segment scatters in all.
inline float hazeScatterWeight(float t, float sigma, float t0, float t1, HazeGuide g) {
  return sigma * exp(-sigma * (t - t0)) / hazeDistancePdf(t, sigma, t0, t1, g);
}

/// The scatter point's light, chosen among several drawn there (resampled importance sampling, Talbot's):
/// each candidate weighed by what it would give the eye, one kept with the chance its weight has of their
/// sum; the kept one's light then counts for all of them, times (sum of the weights) / (candidates x its
/// weight). A candidate of weight 0 counts as one of them. Unbiased whatever the weights, as long as a light
/// that gives anything weighs above 0.
struct HazeReservoir {
  float sum;    // of the weights so far
  float kept;   // the kept candidate's weight; 0: none yet
  bool  taken;  // the last candidate seen is now the kept one
};

inline HazeReservoir hazeReservoir() {
  HazeReservoir r = {};
  r.sum           = 0.0F;
  r.kept          = 0.0F;
  r.taken         = false;
  return r;
}

/// Whether a candidate of weight w needs a number drawn: only where there is one to take the place of, so a
/// single candidate draws none
inline bool hazeReservoirNeedsDraw(HazeReservoir r, float w) {
  return w > 0.0F && r.sum > 0.0F;
}

/// The reservoir once it has seen a candidate of weight w, `taken` if that one is now the kept one
inline HazeReservoir hazeReservoirTake(HazeReservoir r, float w, float u) {
  r.taken = false;
  if(!(w > 0.0F))
    return r;
  r.sum += w;
  if(r.kept > 0.0F && u * r.sum >= w)
    return r;
  r.kept  = w;
  r.taken = true;
  return r;
}

/// What the kept candidate's light over its pdf is multiplied by, of `count` candidates; 0 for none
inline float hazeReservoirWeight(HazeReservoir r, int count) {
  return r.kept > 0.0F ? r.sum / (float(count) * r.kept) : 0.0F;
}

// --- a point of the air's light, of every kind of light there is (weather_trace.h.slang's airLightAt)

/// The candidates a still's point of the air draws of a kind of light that has several (the old renderer's
/// hazeCandidates), so a weak lamp's beam among bright ones is found as often as the old still found it
static const uint kAirLightCandidates = 4u;

/// How many candidates a point of the air draws of a kind of light with `lights` of it to draw from: one of a
/// kind with one light (the environment, the sun, a lone lamp), and in a moving frame (`still` false), which
/// Ray Reconstruction denoises
inline uint airCandidatesOf(uint lights, bool still) {
  return still && lights > 1u ? kAirLightCandidates : 1u;
}

/// The number the c-th of `count` candidates of a kind draws its light by, from a uniform `u`: its own of
/// `count` equal slices of [0, 1), so they spread over the kind's lights and together draw as one number does
inline float airCandidatePick(uint c, uint count, float u) {
  return hazeMin((float(c) + u) / float(count), 0.99999994F);
}

/// The candidates of every kind of light, one kept (resampled importance sampling; each kind its own domain,
/// a kind of `count` candidates the balance heuristic's share of a `count`th each): `sum` of the candidates'
/// shares of their weights, `kept` the kept one's whole weight (what it would give over its pdf)
struct AirReservoir {
  float sum;
  float kept;   // 0: none yet
  bool  taken;  // the last candidate seen is now the kept one
};

inline AirReservoir airReservoir() {
  AirReservoir r = {};
  r.sum          = 0.0F;
  r.kept         = 0.0F;
  r.taken        = false;
  return r;
}

/// The reservoir once it has seen a candidate of weight `weight`, one of `count` of its kind, `u` uniform
inline AirReservoir airReservoirTake(AirReservoir r, float weight, uint count, float u) {
  r.taken           = false;
  const float share = weight / float(count);
  if(!(share > 0.0F))
    return r;
  r.sum += share;
  if(r.kept > 0.0F && u * r.sum >= share)
    return r;
  r.kept  = weight;
  r.taken = true;
  return r;
}

/// What the kept candidate's light over its pdf is multiplied by; 0 for none
inline float airReservoirWeight(AirReservoir r) {
  return r.kept > 0.0F ? r.sum / r.kept : 0.0F;
}

// --- uneven haze: thicker near the floor, in patches

struct HazeShape {
  float floorY;        // the floor's height
  float invHeight;     // 1 / H; 0: even through the height
  float patches;       // 0 to 1: how far the density swings with the noise
  float invPatchSize;  // the noise's frequency, per metre
};

inline bool hazeEven(HazeShape s) {
  return !(s.invHeight > 0.0F) && !(s.patches > 0.0F);
}

/// (1 - e^-x) / x for x >= 0, 1 at 0
inline float hazeOneMinusExpOver(float x) {
  return x > 0.0F ? hazeOneMinusExp(x) / x : 1.0F;
}

/// The height's factor at height y
inline float hazeHeightFactor(HazeShape s, float y) {
  return s.invHeight > 0.0F ? exp(-hazeMax(y - s.floorY, 0.0F) * s.invHeight) : 1.0F;
}

/// The integral of the height's factor along o + t d (d unit) from ta to tb: the stretch below the floor at
/// 1, the rest e^(-z/H) over z rising or falling linearly, from its lower end so nothing overflows
inline float hazeHeightDepth(HazeShape s, float3 o, float3 d, float ta, float tb) {
  const float len = hazeMax(tb - ta, 0.0F);
  if(!(s.invHeight > 0.0F) || !(len > 0.0F))
    return len;
  const float za = o.y + d.y * ta - s.floorY;
  const float zb = o.y + d.y * tb - s.floorY;
  if(za <= 0.0F && zb <= 0.0F)
    return len;
  float below = 0.0F;
  float zLo   = hazeMin(za, zb);
  float zHi   = hazeMax(za, zb);
  if(zLo < 0.0F) {
    // it crosses the floor (d.y is not 0: the ends' heights differ in sign)
    const float tf = (s.floorY - o.y) / d.y;
    below          = za < 0.0F ? tf - ta : tb - tf;
    below          = hazeClamp(below, 0.0F, len);
    zLo            = 0.0F;
  }
  const float above = len - below;
  return below + exp(-zLo * s.invHeight) * above * hazeOneMinusExpOver((zHi - zLo) * s.invHeight);
}

/// The length from a point at height z (above the floor) along a ray rising k per unit (k = d.y) over which
/// the height's factor integrates to tau, at most `most`
inline float hazeExponentialInvert(float z, float k, float tau, float invHeight, float most) {
  if(!(tau > 0.0F))
    return 0.0F;
  const float H   = 1.0F / invHeight;
  const float A   = exp(-z * invHeight);  // the factor where it starts
  float       len = 0.0F;
  if(abs(k) * most * invHeight < kHazeLevel)
    len = A > 0.0F ? tau / A : most;  // all but level
  else if(k > 0.0F) {
    // rising: the factor falls, tau = (H / k) A (1 - e^(-k len / H))
    const float q = A > 0.0F ? tau * k * invHeight / A : 1.0F;
    len           = q < 1.0F ? H / k * hazeMinusLogOneMinus(q) : most;
  } else {
    // falling: tau = (H / |k|) A (e^(|k| len / H) - 1)
    const float m = -k;
    const float p = A > 0.0F ? tau * m * invHeight / A : kHazeEndless;
    len = p < kHazeFallingSeries ? H / m * hazeMinusLogOneMinus(p / (1.0F + p)) : (H * log(A + tau * m * invHeight) + z) / m;
  }
  return hazeClamp(len, 0.0F, most);
}

/// The distance t in [ta, tb] at which hazeHeightDepth from ta reaches tau (0 to its whole)
inline float hazeHeightInvert(HazeShape s, float3 o, float3 d, float ta, float tb, float tau) {
  const float len = hazeMax(tb - ta, 0.0F);
  if(!(s.invHeight > 0.0F))
    return ta + hazeClamp(tau, 0.0F, len);
  const float za = o.y + d.y * ta - s.floorY;
  const float zb = o.y + d.y * tb - s.floorY;
  if(za <= 0.0F && zb <= 0.0F)
    return ta + hazeClamp(tau, 0.0F, len);
  if(za < 0.0F) {
    // below the floor first, then rising out of it
    const float tf = hazeClamp((s.floorY - o.y) / d.y, ta, tb);
    if(tau <= tf - ta)
      return ta + hazeMax(tau, 0.0F);
    return tf + hazeExponentialInvert(0.0F, d.y, tau - (tf - ta), s.invHeight, tb - tf);
  }
  if(zb < 0.0F) {
    // falling to the floor, then below it
    const float tf    = hazeClamp((s.floorY - o.y) / d.y, ta, tb);
    const float upper = hazeHeightDepth(s, o, d, ta, tf);
    if(tau <= upper)
      return ta + hazeExponentialInvert(za, d.y, tau, s.invHeight, tf - ta);
    return tf + hazeClamp(tau - upper, 0.0F, tb - tf);
  }
  return ta + hazeExponentialInvert(za, d.y, tau, s.invHeight, len);
}

/// A smooth noise in [-1, 1]: two octaves of value noise on an integer lattice, quintic between
inline float hazeHash(int x, int y, int z) {
  const uint h = hazeLowbias32(uint(x) * kHazeHashX ^ uint(y) * kHazeHashY ^ uint(z) * kHazeHashZ);
  return float(h >> 8) * kHazeUnit;
}

inline float hazeValueNoise(float3 p) {
  const float3 c     = float3(floor(p.x), floor(p.y), floor(p.z));
  const float3 f     = p - c;
  const float3 w     = f * f * f * (f * (f * 6.0F - 15.0F) + 10.0F);
  const int    x     = int(c.x);
  const int    y     = int(c.y);
  const int    z     = int(c.z);
  const float  a     = hazeHash(x, y, z) + (hazeHash(x + 1, y, z) - hazeHash(x, y, z)) * w.x;
  const float  b     = hazeHash(x, y + 1, z) + (hazeHash(x + 1, y + 1, z) - hazeHash(x, y + 1, z)) * w.x;
  const float  e     = hazeHash(x, y, z + 1) + (hazeHash(x + 1, y, z + 1) - hazeHash(x, y, z + 1)) * w.x;
  const float  g     = hazeHash(x, y + 1, z + 1) + (hazeHash(x + 1, y + 1, z + 1) - hazeHash(x, y + 1, z + 1)) * w.x;
  const float  lowZ  = a + (b - a) * w.y;
  const float  highZ = e + (g - e) * w.y;
  return lowZ + (highZ - lowZ) * w.z;
}

inline float hazeNoise(float3 p) {
  return 2.0F
             * (kHazeFirstOctave * hazeValueNoise(p)
                + kHazeSecondOctave * hazeValueNoise(p * kHazeOctaveScale + float3(17.1F, 9.3F, 41.7F)))
         - 1.0F;
}

/// The patches' factor at x: 1 + patches x noise, 0 to 2
inline float hazePatchFactor(HazeShape s, float3 x) {
  return s.patches > 0.0F ? hazeMax(1.0F + s.patches * hazeNoise(x * s.invPatchSize), 0.0F) : 1.0F;
}

/// The density at x relative to the extinction at the floor
inline float hazeDensity(HazeShape s, float3 x) {
  return hazeHeightFactor(s, x.y) * hazePatchFactor(s, x);
}

/// The camera's segment as the uneven haze is integrated over it: the height's depth, split in kHazeStrata
/// strata of equal depth, each with the patches' factor at a point of it (the same jitter in each)
struct HazeColumn {
  float depth;    // hazeHeightDepth over the segment
  float factor0;  // the patches' factor in each stratum (four fields: an array in this struct costs the
  float factor1;  // shader local memory)
  float factor2;
  float factor3;
  float total;  // the segment's optical depth over the extinction: depth x their mean
};

inline float hazeColumnFactor(HazeColumn c, int i) {
  return i == 0 ? c.factor0 : (i == 1 ? c.factor1 : (i == 2 ? c.factor2 : c.factor3));
}

inline HazeColumn hazeColumn(HazeShape s, float3 o, float3 d, float t0, float t1, float jitter) {
  HazeColumn c = {};
  c.depth      = hazeHeightDepth(s, o, d, t0, t1);
  c.factor0    = 1.0F;
  c.factor1    = 1.0F;
  c.factor2    = 1.0F;
  c.factor3    = 1.0F;
  if(s.patches > 0.0F) {
    const float q = c.depth / float(kHazeStrata);
    c.factor0     = hazePatchFactor(s, o + d * hazeHeightInvert(s, o, d, t0, t1, (0.0F + jitter) * q));
    c.factor1     = hazePatchFactor(s, o + d * hazeHeightInvert(s, o, d, t0, t1, (1.0F + jitter) * q));
    c.factor2     = hazePatchFactor(s, o + d * hazeHeightInvert(s, o, d, t0, t1, (2.0F + jitter) * q));
    c.factor3     = hazePatchFactor(s, o + d * hazeHeightInvert(s, o, d, t0, t1, (3.0F + jitter) * q));
  }
  c.total = c.depth * 0.25F * (c.factor0 + c.factor1 + c.factor2 + c.factor3);
  return c;
}

/// The column's optical depth (over the extinction) up to where the height's depth is tauH
inline float hazeColumnDepthTo(HazeColumn c, float tauH) {
  const float q   = c.depth / float(kHazeStrata);
  float       acc = 0.0F;
  for(int i = 0; i < kHazeStrata; i++)
    acc += hazeColumnFactor(c, i) * hazeClamp(tauH - float(i) * q, 0.0F, q);
  return acc;
}

/// The patches' factor of the stratum the height's depth tauH falls in
inline float hazeColumnFactorAt(HazeColumn c, float tauH) {
  const float q = c.depth / float(kHazeStrata);
  return hazeColumnFactor(c, q > 0.0F ? hazeClampInt(int(tauH / q), 0, kHazeStrata - 1) : 0);
}

/// The height's depth at which the column's optical depth reaches tauHat (0 to c.total)
inline float hazeColumnHeightDepthAt(HazeColumn c, float tauHat) {
  const float q   = c.depth / float(kHazeStrata);
  float       acc = 0.0F;
  for(int i = 0; i < kHazeStrata; i++) {
    const float f    = hazeColumnFactor(c, i);
    const float next = acc + f * q;
    if(tauHat <= next && f > 0.0F)
      return float(i) * q + (tauHat - acc) / f;
    acc = next;
  }
  return c.depth;
}

/// A distance on the camera's segment drawn by the column's transmittance (the uneven haze's
/// hazeSampleTransmittance), `u` in [0, 1)
inline float hazeColumnSampleTransmittance(HazeShape s, HazeColumn c, float3 o, float3 d, float sigma, float t0, float t1, float u) {
  const float tauHat = hazeSampleTransmittance(u, sigma, 0.0F, c.total);
  return hazeHeightInvert(s, o, d, t0, t1, hazeColumnHeightDepthAt(c, tauHat));
}

/// The density the uneven haze's mixture draws t with (hazeDistancePdf's)
inline float hazeColumnDistancePdf(HazeShape s, HazeColumn c, float3 o, float3 d, float sigma, float t0, float t, HazeGuide g) {
  const float tauH            = hazeHeightDepth(s, o, d, t0, t);
  const float slope           = sigma * hazeHeightFactor(s, o.y + d.y * t) * hazeColumnFactorAt(c, tauH);
  const float byTransmittance = slope * exp(-sigma * hazeColumnDepthTo(c, tauH)) / hazeOneMinusExp(sigma * c.total);
  if(!g.on)
    return byTransmittance;
  return (1.0F - kHazeGuideShare) * byTransmittance + kHazeGuideShare * hazeEquiangularPdf(t, g);
}

/// The uneven haze's hazeScatterWeight: the density where the point lands (with its patches) and the
/// column's transmittance to it, over the density it was drawn with
inline float hazeColumnScatterWeight(HazeShape s, HazeColumn c, float3 o, float3 d, float sigma, float t0, float t, HazeGuide g) {
  const float pdf = hazeColumnDistancePdf(s, c, o, d, sigma, t0, t, g);
  if(!(pdf > 0.0F))
    return 0.0F;
  const float tauHat = hazeColumnDepthTo(c, hazeHeightDepth(s, o, d, t0, t));
  return sigma * hazeDensity(s, o + d * t) * exp(-sigma * tauHat) / pdf;
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#else
#undef hazeMin
#undef hazeMax
#undef hazeClamp
#undef hazeClampInt
#endif
#endif
