// The weather as the path tracer meets it (path_trace.slang includes it; PathFrame::weather): the haze on
// the camera's segment (haze.h), the ground's water (ground_water.h: the floor's damp and puddles, a body of
// water the rays meet, refract through and are absorbed in, the shadow catcher), the rain where it lands
// (rain.h: what it wets and the rings on its puddles, under what its shelter map leaves open), and the water
// the rain left on a figure's skin (water.h.slang). The old renderer's gltf_pathtrace.slang and
// pathtrace_functions.h.slang, put on this path tracer's lights.
//
// The haze, the water and the catcher are lit at a point in the air by a light sample of each kind there is
// (the environment, the sun, the scene's lights, its emitting triangles; a still's lights and triangles four
// each, stratified, where there are several, as the old still's haze drew four), one kept by what it would
// give (resampled importance sampling over them, each kind its own domain), one shadow ray for it: the old
// renderer's light pick weighed its lights so too.
#ifndef FV_WEATHER_TRACE_H_SLANG
#define FV_WEATHER_TRACE_H_SLANG

#include "ground_water.h"
#include "haze.h"
#include "rain.h"
#include "water.h.slang"
#include "weather_io.h"

/// Hit::part's for the body of water's surface, which is no part
static const uint kWaterPart = 0xFFFFFFFEu;
/// The kinds of light a point in the air is lit by: the environment, the sun, the scene's lights and its
/// emitting triangles
static const uint kWeatherKinds   = 4;
static const uint kWeatherEnv     = 0;
static const uint kWeatherSun     = 1;
static const uint kWeatherLamp    = 2;
static const uint kWeatherEmitter = 3;
/// A haze segment shorter than this, or a weight under this, is none
static const float kWeatherNothing = 1e-20;
/// The least random number's complement a free path is drawn from, so its logarithm stays finite
static const float kWeatherLeastUniform = 1e-30;
/// A surface faces up enough to hold a puddle from the first of these, wholly from the second (the old
/// renderer's: a shelf, not a slope)
static const float kWeatherFlatFrom = 0.97;
static const float kWeatherFlatFull = 0.995;
/// How rough a surface must be for its pores to soak up rain, perceptual: none under the first, wholly from
/// the second (the old renderer's rainWetMaterial)
static const float kWeatherPorousFrom = 0.1;
static const float kWeatherPorousFull = 0.5;
/// The skin's water (the old renderer's sweat's response, set by eye): the damp skin's tint and the roughness
/// its lobes go down to, a dome's coat (water's 2% head on, half the coat's fixed 4%) and its roughness
static const float3 kWaterFilmTint      = float3(0.88, 0.86, 0.85);
static const float  kWaterFilmRoughness = 0.2;
static const float  kWaterCoat          = 0.5;
static const float  kWaterDropRoughness = 0.03;
/// The water surface's lobe, from its averaged-out slopes: alpha^2 + 2 variance (Beckmann's), at least the
/// microfacets' least
static const float kWaterLeastAlpha = 0.0014142;

bool hasWeather(PathFrame frame)
{
  return frame.weather != nullptr;
}

GroundMotion weatherMotion(PathFrame frame)
{
  return groundMotion(frame.weather[0].waterTime, frame.weather[0].waterHeading);
}

/// Whether the ground is the shadow catcher: the shadows alone over the background
bool groundIsCatcher(PathFrame frame)
{
  return hasWeather(frame) && (frame.weather[0].flags & kWeatherCatcher) != 0 && frame.groundColor.w != 0.0;
}

/// Whether the ground is a floor under a body of water
bool groundHasWater(PathFrame frame)
{
  return hasWeather(frame) && (frame.weather[0].flags & kWeatherWater) != 0 && frame.weather[0].waterDepth > 0.0
         && frame.groundColor.w != 0.0;
}

float waterLevel(PathFrame frame)
{
  return frame.ground.x + frame.weather[0].waterDepth;
}

float waterWavesOf(PathFrame frame)
{
  return groundWaterWaves(frame.weather[0].waterWaves, frame.weather[0].waterDepth);
}

/// Whether `pos` is under the water's surface, waves and all
bool weatherInWater(PathFrame frame, float3 pos)
{
  return groundHasWater(frame) && groundUnderWater(weatherMotion(frame), pos, waterLevel(frame), waterWavesOf(frame));
}

/// What a shadow ray keeps of its light through the body of water (groundWaterShadowTransmittance); 1 without
/// one
float3 weatherShadow(PathFrame frame, float3 origin, float3 direction, float tMax)
{
  if(!groundHasWater(frame))
    return float3(1.0);
  return groundWaterShadowTransmittance(weatherMotion(frame), origin, direction, tMax, waterLevel(frame), waterWavesOf(frame),
                                        frame.weather[0].groundRipples);
}

/// A shadow ray's light through the scene and the water
float3 weatherVisibility(PathFrame frame, float3 origin, float3 direction, float tMax, inout uint seed)
{
  const float through = visibility(frame, origin, direction, tMax, 0.0, seed);
  return through > 0.0 ? through * weatherShadow(frame, origin, direction, tMax) : float3(0.0);
}

// --- a point in the air lit by any light

/// A light sample from a point: toward the light, its radiance over its pdf (a point's or a sharp sun's
/// irradiance), and how far its shadow ray goes; `point` where it is when it is a place (a lamp, an emitter)
struct WeatherLight
{
  float3 toLight;
  float3 light;
  float  tMax;
  float3 point;
  bool   placed;
};

/// A light sample that gives nothing
WeatherLight noWeatherLight()
{
  WeatherLight none = {};
  none.tMax         = kRayFar;
  return none;
}

/// One of the scene's lights for a sample at `pos` in the air, drawn by `u` as pickLight draws them but by
/// their strength there alone (no surface to face): `chance` the one picked's; -1 where none could light it
int pickLightInAir(PathFrame frame, float3 pos, float u, out float chance)
{
  chance       = 0.0;
  const uint n = frame.lightCount;
  if(n == 0)
    return -1;
  if(n > kMostLightsWeighed)
  {
    chance = 1.0 / float(n);
    return int(min(uint(u * float(n)), n - 1));
  }
  u              = min(u, kBelowOne);
  float total    = 0.0;
  float estimate = 0.0;
  int   picked   = -1;
  for(uint i = 0; i < n; ++i)
  {
    const GpuLight light = frame.lights[i];
    float          e     = maxChannel(light.intensity.rgb);
    if(light.type != kLightDirectional)
    {
      const float3 offset = light.position.xyz - pos;
      const float  d2     = dot(offset, offset);
      if(d2 > 0.0)
        e *= lightShape(frame.lightProfiles, light, -offset * rsqrt(d2)) / max(d2, kMinLightDistance2);
    }
    if(!(e > 0.0))
      continue;
    total += e;
    const float share = e / total;
    if(u < share)
    {
      picked   = int(i);
      estimate = e;
      u        = min(u / share, kBelowOne);
    }
    else
      u = min((u - share) / (1.0 - share), kBelowOne);
  }
  if(picked < 0)
    return -1;
  chance = estimate / total;
  return picked;
}

/// A light sample of kind `kind` from `pos`, `pick` the number that draws which of the scene's lights or its
/// emitting triangles (airCandidatePick's); one that gives nothing has a light of 0
WeatherLight weatherLightOf(PathFrame frame, uint kind, float3 pos, float pick, inout uint seed)
{
  WeatherLight l = {};
  l.tMax         = kRayFar;
  float pdf      = 0.0;
  if(kind == kWeatherEnv)
  {
    const float3 radiance = sampleEnvironment(frame, rand3(seed), l.toLight, pdf);
    l.light               = pdf > 0.0 ? radiance / pdf : float3(0.0);
  }
  else if(kind == kWeatherSun)
  {
    const float3 radiance = sampleSun(frame, float2(rand(seed), rand(seed)), l.toLight, pdf) * sunThroughAt(frame, pos, l.toLight);
    l.light               = pdf == DIRAC ? radiance : (pdf > 0.0 ? radiance / pdf : float3(0.0));
  }
  else if(kind == kWeatherLamp)
  {
    float     chance;
    const int picked = pickLightInAir(frame, pos, pick, chance);
    if(picked >= 0 && chance > 0.0)
    {
      const GpuLight light    = frame.lights[picked];
      const float3   radiance = sampleLight(frame.lightProfiles, light, pos, float2(rand(seed), rand(seed)), l.toLight, pdf, l.tMax);
      l.light                 = (pdf == DIRAC ? radiance : (pdf > 0.0 ? radiance / pdf : float3(0.0))) / chance;
      l.placed                = light.type != kLightDirectional;
      l.point                 = pos + l.toLight * min(l.tMax, length(light.position.xyz - pos));
    }
  }
  else
  {
    const float3 radiance = sampleEmitter(frame, pos, float3(pick, rand(seed), rand(seed)), l.toLight, pdf, l.tMax);
    l.light               = pdf > 0.0 ? radiance / pdf : float3(0.0);
    l.placed              = pdf > 0.0;
    l.point               = pos + l.toLight * l.tMax;
  }
  if(any(isnan(l.light)) || any(isinf(l.light)))
    l.light = float3(0.0);
  return l;
}

/// Whether there is light of kind `kind`
bool weatherHasKind(PathFrame frame, uint kind)
{
  if(kind == kWeatherEnv)
    return environmentLights(frame);
  if(kind == kWeatherSun)
    return sunOn(frame);
  if(kind == kWeatherLamp)
    return frame.lightCount > 0;
  return frame.emitterCount > 0;
}

// --- a point of the air lit by the lights: the haze's, the water's, the shadow catcher's. Each kind of
// light a candidate, a still's lamps and emitting triangles several each where there are several
// (airCandidatesOf: the old still's hazeCandidates), one kept by what it would give (its weight), one shadow
// ray for it. One call site each in the path tracer (the haze after its loop, the water's or the catcher's in
// it): the driver inlines every call, and each is a copy of every light's sampling, in a loop of its own.

/// The candidates a point of the air draws of kind `kind`
uint airCandidatesFor(PathFrame frame, uint kind)
{
#if FV_DLSS_FRAME
  const bool still = false;
#else
  const bool still = true;
#endif
  if(kind == kWeatherLamp)
    return airCandidatesOf(frame.lightCount, still);
  if(kind == kWeatherEmitter)
    return airCandidatesOf(frame.emitterCount, still);
  return 1;
}

/// What a point of the air asks of the lights (AirQuery::mode): none, the haze's, the water's, the catcher's
static const uint kAirNone    = 0;
static const uint kAirHaze    = 1;
static const uint kAirWater   = 2;
static const uint kAirCatcher = 3;

/// A point of the air the lights light: where, the way the camera's path goes through it (the light leaves
/// toward the eye along -dir; the catcher's, up), what it asks, and what the haze's weighs its light by (its
/// extinction and its shape, for the haze on the light's way); `weight` what scatters it toward the eye, of
/// the light it is lit by (the water's)
struct AirQuery
{
  float3    pos;
  float3    dir;
  uint      mode;
  float     sigma;
  HazeShape shape;
  float3    weight;
};

AirQuery noAirQuery()
{
  AirQuery q = {};
  q.mode     = kAirNone;
  return q;
}

/// What `q`'s point gets of the lights: the haze's and the water's, the light it scatters toward the eye per
/// unit of its scattering (the kept candidate's light through what shadows it, times the phase function, and
/// the haze on the light's way), weighed for all the candidates (AirReservoir); the catcher's, the kept
/// light's visibility (1 where it is lit, and where no light is)
float3 airLightAt(PathFrame frame, AirQuery q, inout uint seed)
{
  const PathWeather w         = frame.weather[0];
  const bool        even      = hazeEven(q.shape);
  const float3      up        = float3(0.0, 1.0, 0.0);
  WeatherLight      kept      = noWeatherLight();
  float             keptPhase = 0.0, keptAir = 0.0;
  AirReservoir      reservoir = airReservoir();
  // the candidates, each kind's in turn, stratified over its lights, kept as they come (one number each)
  [loop]
  for(uint k = 0; k < kWeatherKinds; ++k)
  {
    if(!weatherHasKind(frame, k))
      continue;
    const uint count = airCandidatesFor(frame, k);
    [loop]
    for(uint j = 0; j < count; ++j)
    {
      const WeatherLight c     = weatherLightOf(frame, k, q.pos, airCandidatePick(j, count, rand(seed)), seed);
      float              phase = 1.0, air = 1.0, weight = 0.0;
      if(q.mode == kAirHaze)
      {
        phase                 = hazePhase(dot(q.dir, c.toLight), w.hazeAnisotropy);
        const float airLength = min(c.tMax, hazeExitDistance(q.pos, c.toLight, w.hazeSphere.xyz, w.hazeSphere.w));
        air                   = exp(-q.sigma * (even ? airLength : hazeHeightDepth(q.shape, q.pos, c.toLight, 0.0, airLength)));
        weight                = phase * air * luminance(c.light);
      }
      else if(q.mode == kAirWater)
      {
        phase  = waterMoleculePhase(dot(q.dir, c.toLight));
        weight = phase * luminance(c.light);
      }
      else
        weight = luminance(c.light) * max(dot(c.toLight, up), 0.0);
      if(!(weight > 0.0))
        continue;
      reservoir = airReservoirTake(reservoir, weight, count, rand(seed));
      if(reservoir.taken)
      {
        kept      = c;
        keptPhase = phase;
        keptAir   = air;
      }
    }
  }
  if(!(reservoir.kept > 0.0) || !(reservoir.sum > kWeatherNothing))
    return q.mode == kAirCatcher ? float3(1.0) : float3(0.0);
  // (one shadow ray, whatever asked: the catcher's off its plane, no water under it)
  const float3 through = weatherVisibility(frame, leaveSurface(q.pos, q.mode == kAirCatcher ? up : kept.toLight), kept.toLight, kept.tMax, seed);
  if(q.mode == kAirCatcher)
    return float3(through.x);
  return kept.light * through * keptPhase * keptAir * airReservoirWeight(reservoir);
}

// --- the haze on the camera's segment

/// A point of a lamp or an emitter drawn from `from`, for the haze's equiangular draw to aim at: false where
/// the scene has none (its points then go by the transmittance)
bool hazeGuidePoint(PathFrame frame, float3 from, inout uint seed, out float3 point)
{
  point               = from;
  const bool lamps    = frame.lightCount > 0;
  const bool emitters = frame.emitterCount > 0;
  if(lamps && (!emitters || rand(seed) < 0.5))
  {
    float     chance;
    const int picked = pickLightInAir(frame, from, rand(seed), chance);
    if(picked < 0 || frame.lights[picked].type == kLightDirectional)
      return false;
    point = frame.lights[picked].position.xyz;
    return true;
  }
  if(!emitters)
    return false;
  const float3     xi   = rand3(seed);
  const GpuEmitter e    = frame.emitters[drawEmitter(frame, xi.x)];
  const float      s    = sqrt(xi.y);
  point                 = e.p0.xyz * (s * (1.0 - xi.z)) + e.p1.xyz * (1.0 - s) + e.p2.xyz * (s * xi.z);
  return true;
}

/// The haze on the camera's segment from the eye along `dir` (unit) to `tEnd` (kRayFar for a miss: to the
/// haze's edge): what gets through of the light behind it, and the light it scatters toward the eye, from
/// one scatter point lit by one light sample and one shadow ray (airLightAt), drawn half by the transmittance
/// and half toward a guide point on a lamp or an emitter (the old renderer's hazeCameraSegment)
float3 hazeAlong(PathFrame frame, float3 sample, float3 dir, float tEnd, inout uint seed)
{
  const PathWeather w   = frame.weather[0];
  const float3      eye = frame.eye.xyz;
  const float2      seg = hazeSegment(eye, dir, tEnd, w.hazeSphere.xyz, w.hazeSphere.w);
  if(!(seg.y > seg.x))
    return sample;
  AirQuery q          = noAirQuery();
  q.mode              = kAirHaze;
  q.dir               = dir;
  q.sigma             = w.hazeExtinction;
  q.shape.floorY      = w.hazeFloor;
  q.shape.invHeight   = w.hazeInvHeight;
  q.shape.patches     = w.hazePatches;
  q.shape.invPatchSize = w.hazeInvPatchSize;
  const float sigma   = q.sigma;
  const bool  even    = hazeEven(q.shape);
  HazeColumn  column  = {};
  float       transmittance = 1.0;
  if(even)
    transmittance = exp(-sigma * (seg.y - seg.x));
  else
  {
    column = hazeColumn(q.shape, eye, dir, seg.x, seg.y, rand(seed));
    if(!(column.total > 0.0))
      return sample;  // the segment runs where the haze has thinned to nothing
    transmittance = exp(-sigma * column.total);
  }
  const float3 behind = sample * transmittance;

  // the guide, from somewhere on the segment, and the scatter point: toward its point, or by the transmittance
  const float  guideU    = rand(seed);
  const float3 guideFrom = eye + dir * (even ? hazeSampleTransmittance(guideU, sigma, seg.x, seg.y)
                                             : hazeColumnSampleTransmittance(q.shape, column, eye, dir, sigma, seg.x, seg.y, guideU));
  float3       at;
  const bool   aimed  = hazeGuidePoint(frame, guideFrom, seed, at);
  const HazeGuide guide = aimed ? hazeGuide(eye, dir, seg.x, seg.y, at, true) : hazeNoGuide();
  const float  choice = rand(seed);
  const float  placeU = rand(seed);
  float        t;
  if(even)
    t = hazeSampleDistance(placeU, choice, sigma, seg.x, seg.y, guide);
  else
    t = (guide.on && choice < kHazeGuideShare) ? hazeSampleEquiangular(placeU, seg.x, seg.y, guide)
                                               : hazeColumnSampleTransmittance(q.shape, column, eye, dir, sigma, seg.x, seg.y, placeU);
  q.pos               = eye + dir * t;
  const float scatter = even ? hazeScatterWeight(t, sigma, seg.x, seg.y, guide)
                             : hazeColumnScatterWeight(q.shape, column, eye, dir, sigma, seg.x, t, guide);
  float3 inScatter    = scatter * airLightAt(frame, q, seed);
  // a still cuts the haze's rare bright samples to the firefly clamp (a scatter point by an emitter's face);
  // a moving frame keeps them for Ray Reconstruction
#if !FV_DLSS_FRAME
  const float brightest = maxChannel(inScatter);
  if(brightest > frame.fireflyClamp)
    inScatter *= frame.fireflyClamp / brightest;
#endif
  return behind + inScatter;
}

/// The haze between the eye and what the camera's ray met at `point` (`met`), or along `direction` where it
/// met nothing: the path's light `sample` behind it dimmed and the haze's own added. From the pinhole's eye:
/// the haze isn't defocused.
float3 throughHaze(PathFrame frame, float3 sample, bool met, float3 point, float3 direction, inout uint seed)
{
  if(!hasWeather(frame) || !(frame.weather[0].hazeExtinction > 0.0) || !(frame.weather[0].hazeSphere.w > 0.0))
    return sample;
  float3 dir  = direction;
  float  tEnd = kRayFar;
  if(met)
  {
    const float3 toHit = point - frame.eye.xyz;
    tEnd               = length(toHit);
    if(!(tEnd > kWeatherNothing))
      return sample;
    dir = toHit / tEnd;
  }
  return hazeAlong(frame, sample, dir, tEnd, seed);
}

// --- the body of water and the shadow catcher, a point of the air a segment

/// What a segment the path goes along asks of the lights (airLightAt, its one call in the path's loop): under
/// the body of water (`inWater`), the light its water scatters toward the ray from one point drawn along it by
/// its least extinction (`weight` that point's scattering, the water's transmittance to it, over its pdf:
/// per unit of the path's throughput, which the segment's extinction is charged to apart from this), `length`
/// long (kRayFar: no floor under it); met on the shadow catcher, its light's visibility there; else none
AirQuery weatherAirQuery(PathFrame frame, bool inWater, bool met, Hit hit, RayDesc ray, float length, inout uint seed)
{
  if(!hasWeather(frame))
    return noAirQuery();
  if(inWater)
  {
    const float3 sigmaT  = kWaterExtinction;
    const float  sigmaLo = min(sigmaT.x, min(sigmaT.y, sigmaT.z));
    const float  span    = length < kRayFar ? 1.0 - exp(-sigmaLo * length) : 1.0;
    if(!(span > 0.0))
      return noAirQuery();
    const float t   = -log(max(1.0 - rand(seed) * span, kWeatherLeastUniform)) / sigmaLo;
    const float pdf = sigmaLo * exp(-sigmaLo * t) / span;
    if(!(pdf > 0.0))
      return noAirQuery();
    AirQuery q = noAirQuery();
    q.mode     = kAirWater;
    q.pos      = ray.Origin + ray.Direction * t;
    q.dir      = ray.Direction;
    q.weight   = kWaterScattering * exp(-sigmaT * t) / pdf;
    return q;
  }
  if(met && hit.part == kNoPart && groundIsCatcher(frame) && !drawsFlat(frame))
  {
    AirQuery q = noAirQuery();
    q.mode     = kAirCatcher;
    q.pos      = hit.pos;
    q.dir      = float3(0.0, 1.0, 0.0);
    return q;
  }
  return noAirQuery();
}

/// The water's extinction over a segment `length` long
float3 waterExtinctionOver(float length)
{
  return exp(-kWaterExtinction * length);
}

/// Where a ray from `ray.Origin` first meets the body of water's surface before `tMax`, as the path tracer's
/// hit; false where it doesn't
bool waterHit(PathFrame frame, RayDesc ray, float tMax, float coneWidth, out Hit hit)
{
  hit = {};
  if(!groundHasWater(frame))
    return false;
  const GroundMotion        motion   = weatherMotion(frame);
  const float               level    = waterLevel(frame);
  const float               waves    = waterWavesOf(frame);
  const GroundWaterCrossing crossing = groundWaterCrossing(motion, ray.Origin, ray.Direction, tMax, level, waves);
  if(crossing.t < 0.0)
    return false;
  float3            pos  = ray.Origin + ray.Direction * crossing.t;
  const GroundWaves wave = groundWavesAt(motion, pos.xz, 0.0, waves);
  pos.y                  = level + wave.height;  // on the surface, whatever the root finder left
  const float3 up        = normalize(float3(-wave.slope.slope.x, 1.0, -wave.slope.slope.y));
  hit.part               = kWaterPart;
  hit.pos                = pos;
  hit.Ng                 = crossing.fromAbove ? up : -up;
  hit.N                  = hit.Ng;
  hit.Ns                 = hit.Ng;
  hit.shadowPos          = pos;
  hit.cover              = 1.0;
  hit.baseColor          = float3(1.0);
  hit.metallic           = 0.0;
  hit.roughness          = 0.0;
  hit.specular           = 1.0;
  hit.specularColor      = float3(1.0);
  hit.ior                = kWaterIor;
  hit.coneWidth          = coneWidth + frame.pixelAngle * crossing.t;
  return true;
}

// --- the rain where it lands

/// How much of the rain reaches a surface at `pos` facing `normal` (0 to 1; 0 without rain): none under what
/// the shelter map holds over it, none facing down, half on a wall, more turned into the wind
float rainExposure(PathFrame frame, float3 pos, float3 normal)
{
  if(!hasWeather(frame) || !(frame.weather[0].rainWet > 0.0))
    return 0.0;
  const PathWeather w      = frame.weather[0];
  const float       facing = rainFacing(normal, w.rainShear);
  if(facing <= 0.0)
    return 0.0;
  if(w.rainShelter != nullptr)
  {
    const float3 out   = pos + normal * kRainShelterOut;
    const int    texel = rainShelterTexel(out, w.rainShear, w.rainShelterCentre);
    if(texel >= 0 && rainSheltered(pos, normal, w.rainShelter[texel]))
      return 0.0;
  }
  return facing;
}

/// The ground's material at `pos`, for a ray footprint `footprint` wide, `mat` its dry floor's: the water
/// on the floor as the ground's Wet has it and the rain where it reaches it, its damp darker (groundWetAlbedo)
/// and glossier, its top layer water's; its puddles water, smooth but for their ripples and the rain's
/// rings, the detail finer than the footprint in its roughness. The floor's own normal stays flat.
void groundWeather(PathFrame frame, inout PbrMaterial mat, float3 pos, float footprint, float dryRoughness)
{
  mat.faceSided = false;  // a puddle's ripples are its surface, as the water's waves
  if(!hasWeather(frame) || groundIsCatcher(frame))
    return;
  const PathWeather w      = frame.weather[0];
  const float3      up     = float3(0.0, 1.0, 0.0);
  const float       rain   = rainExposure(frame, pos, up);
  const float       amount = max(w.groundWet, w.rainPuddles > 0.0 ? (kGroundPuddlesFrom + (1.0 - kGroundPuddlesFrom) * w.rainPuddles) * rain : 0.0);
  const float       soaked = w.rainWet * rain;
  if(amount <= 0.0 && soaked <= 0.0)
    return;
  GroundWater water = groundWaterAt(weatherMotion(frame), pos.xz, footprint, amount, w.groundRipples);
  water.damp        = max(water.damp, soaked);
  // the drops' rings on its puddles
  if(rain > 0.0 && water.puddle > 0.0)
  {
    const float3 rings = rainRingsAt(pos.xz, footprint, w.rainRate * rain, w.rainTime);
    water.slope += rings.xy * water.puddle;
    water.slopeVariance += rings.z;
  }
  mat.baseColor = lerp(mat.baseColor, groundWetAlbedo(mat.baseColor), water.damp);
  mat.ior2      = lerp(mat.ior2, kWaterIor, water.damp);
  // roughness holds alpha = roughness^2; the ripples' variance adds to the water's alpha^2 (twice the
  // per-axis slope variance, as a Beckmann lobe's)
  const float damp       = lerp(dryRoughness, min(dryRoughness, kGroundDampRoughness), water.damp);
  const float waterAlpha = sqrt(kWaterLeastAlpha * kWaterLeastAlpha + 2.0 * water.slopeVariance);
  mat.roughness          = float2(max(lerp(damp * damp, waterAlpha, water.puddle), kWaterLeastAlpha));
  if(any(water.slope != float2(0.0)))
  {
    mat.N = normalize(float3(-water.slope.x, 1.0, -water.slope.y));
    orthonormalBasis(mat.N, mat.T, mat.B);
    mat.bumpSlopeVariance = -1.0;  // the ripples' tilt on the ground's diffuse: the terminator term
  }
}

/// A mesh's surface wet where the rain reaches it (rainExposure), on the side seen (`Ng`, facing the ray):
/// a porous one (a rough dielectric that `absorbs`: not a skin, an eye or what light goes into) soaks it up
/// and darkens; every one's top layer turns water's, smoother and of water's index. On what is flat and faces
/// up, puddles where the ground's field has them, their surface water, rippled as the ground's are.
void rainWetMaterial(PathFrame frame, inout PbrMaterial mat, float3 pos, float3 Ng, float footprint, bool absorbs)
{
  const float exposure = rainExposure(frame, pos, Ng);
  if(exposure <= 0.0)
    return;
  const PathWeather w        = frame.weather[0];
  const float       wet      = w.rainWet * exposure;
  const float       porosity = absorbs ? (1.0 - mat.metallic) * (1.0 - mat.transmission)
                                             * smoothstep(kWeatherPorousFrom, kWeatherPorousFull, sqrt(mat.roughness.x)) : 0.0;
  mat.baseColor             = lerp(mat.baseColor, groundWetAlbedo(mat.baseColor), wet * porosity);
  const float dampAlpha     = kGroundDampRoughness * kGroundDampRoughness;
  mat.roughness             = lerp(mat.roughness, min(mat.roughness, float2(dampAlpha)), wet);
  if(mat.transmission <= 0.0)
    mat.ior2 = lerp(mat.ior2, kWaterIor, wet * (1.0 - mat.metallic));

  const float flat = smoothstep(kWeatherFlatFrom, kWeatherFlatFull, Ng.y);
  if(w.rainPuddles <= 0.0 || flat <= 0.0)
    return;
  const GroundWater water  = groundWaterAt(weatherMotion(frame), pos.xz, footprint,
                                           (kGroundPuddlesFrom + (1.0 - kGroundPuddlesFrom) * w.rainPuddles) * exposure, w.groundRipples);
  const float       puddle = water.puddle * flat;
  if(puddle <= 0.0)
    return;
  if(absorbs)
    mat.baseColor = lerp(mat.baseColor, groundWetAlbedo(mat.baseColor), puddle * (1.0 - mat.metallic));
  mat.ior2               = lerp(mat.ior2, kWaterIor, puddle);
  const float3 rings      = rainRingsAt(pos.xz, footprint, w.rainRate * exposure, w.rainTime);
  const float2 slope      = water.slope + rings.xy;
  const float  waterAlpha = sqrt(kWaterLeastAlpha * kWaterLeastAlpha + 2.0 * (water.slopeVariance + rings.z));
  mat.roughness           = max(lerp(mat.roughness, float2(waterAlpha), puddle), float2(kWaterLeastAlpha));
  if(any(slope != float2(0.0)))
  {
    mat.N = normalize(lerp(mat.N, normalize(float3(-slope.x, 1.0, -slope.y)), puddle));
    orthonormalBasis(mat.N, mat.T, mat.B);
  }
}

/// The body of water's surface as a material: clear water, refracting into it from above and out of it from
/// below, smooth but for what the footprint averages of its waves, ripples and rings. Its slopes are
/// Gaussian, as a wind's ripples are (Cox and Munk 1954): GGX's long tail made far water reflect the sky
/// too high and too wide.
PbrMaterial waterSurfaceMaterial(PathFrame frame, Hit hit, float footprint)
{
  const PathWeather  w       = frame.weather[0];
  const GroundMotion motion  = weatherMotion(frame);
  const bool         above   = hit.Ng.y > 0.0;
  const GroundWaves  waves   = groundWavesAt(motion, hit.pos.xz, footprint, waterWavesOf(frame));
  const GroundSlope  ripples = groundRipplesAt(motion, hit.pos.xz, footprint, w.groundRipples);
  float3             rings   = float3(0.0);
  if(w.rainRate > 0.0)
    rings = rainRingsAt(hit.pos.xz, footprint, w.rainRate * rainExposure(frame, hit.pos, float3(0.0, 1.0, 0.0)), w.rainTime);
  const float2 slope    = waves.slope.slope + ripples.slope + rings.xy;
  const float3 up       = normalize(float3(-slope.x, 1.0, -slope.y));
  const float  variance = waves.slope.variance + ripples.variance + rings.z;
  PbrMaterial  mat      = defaultPbrMaterial(float3(1.0), 0.0, 0.0, above ? up : -up, hit.Ng);
  mat.faceSided         = false;  // the waves are the surface, not a map over the flat plane
  const float alpha     = sqrt(kWaterLeastAlpha * kWaterLeastAlpha + 2.0 * variance);
  mat.roughness         = float2(max(alpha, kWaterLeastAlpha));
  mat.gaussianSlopes    = true;
  mat.transmission      = 1.0;
  mat.thickness         = 1.0;  // a volume, so the ray bends; the water's absorption is the path's (tracePath)
  mat.ior1              = above ? 1.0 : kWaterIor;
  mat.ior2              = above ? kWaterIor : 1.0;
  mat.Ns                = mat.N;
  mat.bumpSlopeVariance = 0.0;
  return mat;
}

// --- the skin's water

/// The frame the skin's water lies in at a hit (WaterItem::toTangent's): its tangent along dP/du across the
/// triangle's own normal, its bitangent the normal crossed with it on dP/dv's side
void waterFrame(float3 p0, float3 p1, float3 p2, float2 t0, float2 t1, float2 t2, out float3 T, out float3 B)
{
  const float3 e1  = p1 - p0, e2 = p2 - p0;
  const float2 d1  = t1 - t0, d2 = t2 - t0;
  const float  det = d1.x * d2.y - d2.x * d1.y;
  const float3 n   = normalize(cross(e1, e2));
  T                = float3(1.0, 0.0, 0.0);
  B                = float3(0.0, 1.0, 0.0);
  if(det == 0.0 || any(isnan(n)))
    return;
  const float3 pu = (e1 * d2.y - e2 * d1.y) / det;  // dP/du
  const float3 pv = (e2 * d1.x - e1 * d2.x) / det;  // dP/dv
  const float3 t  = pu - n * dot(n, pu);
  if(dot(t, t) <= 0.0)
    return;
  T                = normalize(t);
  const float hand = dot(cross(pu, pv), n) > 0.0 ? 1.0 : -1.0;
  B                = cross(n, T) * hand;
}

/// Whether a material (a part's GpuPart::material) has a grid in the frame's water tables, and its grid
WaterGrid waterGridOf(PathFrame frame, uint material)
{
  WaterGrid grid = {};
  if(hasWeather(frame) && frame.weather[0].waterGrids != nullptr && material < frame.weather[0].waterGridCount)
    grid = frame.weather[0].waterGrids[material];
  return grid;
}

/// The skin's water over a mesh's material at a hit (water.h.slang's sampleWater): the damp a film, its
/// lobes smoothed and a little darker, as sweat's is; each dome a clear coat of its own, which reflects but
/// doesn't bend what is under it
void skinWater(PathFrame frame, inout PbrMaterial mat, WaterGrid grid, float2 uv, float3 T, float3 B)
{
  const PathWeather w     = frame.weather[0];
  const float4      water = sampleWater(grid, w.waterCells, w.waterRefs, w.waterItems, uv);
  const float       film  = water.w;
  const float       cover = water.z;
  if(film > 0.0)
  {
    mat.baseColor *= lerp(float3(1.0), kWaterFilmTint, film);
    const float filmAlpha  = kWaterFilmRoughness * kWaterFilmRoughness;
    mat.roughness += (min(mat.roughness, float2(filmAlpha)) - mat.roughness) * film;
    mat.specular2Roughness = lerp(mat.specular2Roughness, min(mat.specular2Roughness, kWaterFilmRoughness), film);
  }
  if(cover > 0.0)
  {
    mat.clearcoat          = max(mat.clearcoat, kWaterCoat * cover);
    mat.clearcoatRoughness = lerp(mat.clearcoatRoughness, kWaterDropRoughness, cover);
    const float2 slope     = water.xy;
    mat.Nc                 = normalize(T * slope.x + B * slope.y + mat.N * sqrt(saturate(1.0 - dot(slope, slope))));
  }
}

// --- the weather over a hit's material

/// `mat`, the material of `hit` (seen along `ray`, a cone `footprint` wide there), as the weather has it: the
/// ground's wet floor, the body of water's surface, a mesh wet where the rain reaches it and the skin's
/// water; under the water, what is outside a surface is water, not air
void weatherMaterial(PathFrame frame, inout Hit hit, inout PbrMaterial mat, RayDesc ray, bool inWater)
{
  if(!hasWeather(frame))
    return;
  const float footprint = hit.coneWidth / max(abs(dot(hit.Ng, ray.Direction)), kMinFootprintCos);
  if(hit.part == kWaterPart)
  {
    mat           = waterSurfaceMaterial(frame, hit, footprint);
    hit.baseColor = float3(0.0);  // its guide is its reflection: nothing diffuse
    return;
  }
  if(hit.part == kNoPart)
  {
    if(frame.display != kDisplayClay)
      groundWeather(frame, mat, hit.pos, footprint, hit.roughness);
    if(inWater)
      mat.ior1 = kWaterIor;
    hit.baseColor = mat.baseColor;
    return;
  }
  if(inWater)
  {
    mat.ior1 = kWaterIor;  // submerged skin all but loses its sheen, and glass bends less
    return;
  }
  const GpuPart   part = frame.parts[hit.part];
  const WaterGrid grid = waterGridOf(frame, part.material);
  if(frame.display != kDisplayClay && frame.weather[0].rainWet > 0.0)
    rainWetMaterial(frame, mat, hit.pos, hit.Ng, footprint, (grid.flags & kWaterKeepsDry) == 0);
  if(frame.display != kDisplayClay && (grid.flags & kWaterTakes) != 0)
    skinWater(frame, mat, grid, hit.uv, hit.waterT, hit.waterB);
}

#endif
