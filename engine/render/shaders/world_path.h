// A path through a planet's water and under its sky (path_trace.slang's tracePath, the old renderer's
// gltf_pathtrace.slang and pathtrace_functions.h.slang groundWaterInScatter and waterSurfaceMaterial): where
// the path is, in the air or in which water, what a crossing of the water's surface does to it and the light
// samples taken off its reflection, the light the water scatters toward it on its way, what a shadow ray
// keeps through the water, the bodies it sees where it leaves the scene (in the physical sky, before its
// stars and its moon, behind its air), and what reaches a point of the sun's light: the clouds' shadow, the
// bodies before it and a planet's air over the point (sunThroughAt). Slang alone: it reads the path tracer's
// light samples, its shadow rays and addLight, and is included after them.
#ifndef FV_WORLD_PATH_H
#define FV_WORLD_PATH_H

#include "world_sea.h"
#include "world_sky.h"

bool worldOn(PathFrame frame) {
  return worldHasSea(frame.world);
}

bool pathInWater() {
  return g_pathWater > 0.5 * kNoWorldWater;
}

/// The sun's disk's angular radius, radians: from 1 - cos of it (PathFrame::toSun's w)
float sunAngularRadius(PathFrame frame) {
  return acos(saturate(1.0 - frame.toSun.w));
}

/// What a planet's air leaves of the sky's light on its way to `pos`, against what it leaves where the sky was
/// baked (the scene's origin, on its floor): from the point's own height over the sea and its own vertical,
/// so the light reddens toward the planet's dusk and ends past its terminator (the old renderer's
/// worldSunThrough). Earth's air over the planet's curve: the sky's tables are the scene's (sky_trace.h.slang's
/// skySunThroughOver). 1 off a planet, and under any other sky, which has no air.
float3 worldAirSunThrough(PathFrame frame, float3 pos, float3 toLight) {
  if(frame.sky == nullptr || !worldOn(frame))
    return float3(1.0);
  const Sea   sea    = worldSeaAt(frame.world, 0.0);
  const float height = (seaHeight(sea, pos) - seaHeight(sea, float3(0.0, frame.ground.x, 0.0))) * kSkyKmPerUnit;
  return skySunThroughOver(frame.sky, seaUp(sea, pos), height, toLight);
}

/// What reaches `pos` of the sky's light (the sun, the physical sky's moon) coming from `toLight`: what the
/// physical sky's clouds let through there (sunShareAt), what a planet's bodies leave of its disk and what
/// its air leaves of the light over the point (worldAirSunThrough). Every light sample of the sun and a ray
/// that meets its disk take it, so the land, the water and the air under it are lit alike.
float3 sunThroughAt(PathFrame frame, float3 pos, float3 toLight) {
  float3 through = float3(sunShareAt(frame, pos));
  if(worldOn(frame))
    through *= worldSunThrough(frame.world, pos, toLight, sunAngularRadius(frame)) * worldAirSunThrough(frame, pos, toLight);
  return through;
}

/// How many metres of air a metre the camera sees across counts for (GpuWorld::land's z): the backdrop's
/// air over land round the scene, 1 anywhere else
float worldAirScale(PathFrame frame) {
  return frame.world.land.z > 0.0 ? frame.world.land.z : 1.0;
}

/// The water a path from the eye at `eye` starts in: a lake's or a river's the eye is in (the CPU's,
/// GpuWorld::sea's w: no sphere says where a lake is), the sea under its sphere, else none
float worldEyeWater(PathFrame frame, float3 eye) {
  if(!worldOn(frame))
    return kNoWorldWater;
  if(frame.world.sea.w > 0.5 * kNoWorldWater)
    return frame.world.sea.w;
  return seaUnder(worldSeaAt(frame.world, 0.0), eye) ? 0.0 : kNoWorldWater;
}

/// What a shadow ray from `origin` along `direction`, `tMax` long, keeps of its light through the water it
/// crosses: the path's water (the sea's sphere, or grown to a lake's level), its Fresnel share and its
/// extinction, the caustic over a point under it (seaShadowTransmittance). The lakes' and rivers' meshes
/// let it through (no opacity of their own): their water is this.
float3 worldShadowWater(PathFrame frame, float3 origin, float3 direction, float tMax) {
  if(!worldOn(frame))
    return float3(1.0);
  const float level = pathInWater() ? max(g_pathWater, 0.0) : 0.0;
  return seaShadowTransmittance(worldSeaAt(frame.world, level), origin, direction, tMax);
}

/// The light the water scatters toward a ray along its segment under the surface, from `origin` along
/// `dir` (unit), `length` long (kRayFar: no floor under it): its single scattering (seaScattered), from one
/// point drawn along the segment by its least extinction and a light sample there of the sun and of the
/// environment, each with its shadow ray, which crosses the surface as every one does (worldShadowWater).
/// Per unit of the path's throughput, which the segment's extinction is charged to apart from this. The
/// ray's cone is `coneWidth` across where it starts.
float3 worldWaterInScatter(PathFrame frame, float3 origin, float3 dir, float length, float coneWidth, inout uint seed) {
  const float3 sigmaT  = kSeaExtinction;
  const float  sigmaLo = min(sigmaT.x, min(sigmaT.y, sigmaT.z));
  // the point, drawn as exp(-sigmaLo t) over [0, length): every channel's weight then at most its
  // scattering over sigmaLo
  const float span = length < kRayFar ? 1.0 - exp(-sigmaLo * length) : 1.0;
  if(!(span > 0.0))
    return float3(0.0);
  const float t   = -log(max(1.0 - rand(seed) * span, 1e-30)) / sigmaLo;
  const float pdf = sigmaLo * exp(-sigmaLo * t) / span;
  if(!(pdf > 0.0))
    return float3(0.0);
  const float3 pos   = origin + dir * t;
  const float  cone  = coneWidth + frame.pixelAngle * t;
  float3       light = float3(0.0);
  if(sunOn(frame)) {
    float3       toLight;
    float        lightPdf;
    const float3 radiance = sampleSun(frame, float2(rand(seed), rand(seed)), toLight, lightPdf);
    const float3 given    = lightPdf == DIRAC ? radiance : radiance / lightPdf;
    const float  seen     = visibility(frame, pos, toLight, kRayFar, cone, seed);
    if(seen > 0.0)
      light += given * seen * worldShadowWater(frame, pos, toLight, kRayFar) * seaScattered(dot(dir, toLight))
               * sunThroughAt(frame, pos, toLight);
  }
  if(environmentLights(frame)) {
    float3       toLight;
    float        lightPdf;
    const float3 radiance = sampleEnvironment(frame, rand3(seed), toLight, lightPdf);
    const float  seen     = lightPdf > 0.0 ? visibility(frame, pos, toLight, kRayFar, cone, seed) : 0.0;
    if(seen > 0.0)
      light += radiance / lightPdf * seen * worldShadowWater(frame, pos, toLight, kRayFar) * seaScattered(dot(dir, toLight));
  }
  return exp(-sigmaT * t) / pdf * light;
}

/// A slope drawn from a Gaussian of `variance` per axis (Box-Muller): what a footprint averages out of the
/// waves, drawn a sample at a time, so a far sea's glitter averages as a rough surface does
float2 worldSlopeDraw(float variance, inout uint seed) {
  const float r   = sqrt(-2.0 * log(max(rand(seed), 1e-30)) * variance);
  const float phi = M_TWO_PI * rand(seed);
  return float2(r * cos(phi), r * sin(phi));
}

/// The surface of the planet's water where a path's ray meets it at `hit` (Hit::water: the sea's sphere, or a
/// lake's or a river's mesh at `hit.waterLevel`), coming along `direction`: the water at that level, which
/// side the ray comes from, and the waves there as its footprint sees them
struct WaterFace {
  float      level;      ///< over the sea, metres: 0 the sea
  Sea        sea;        ///< the water at that level
  float3     side;       ///< the planet's vertical turned to the side the ray comes from
  bool       fromAbove;  ///< it comes down onto the water from the air
  SeaSurface surface;    ///< the waves' normal (up) and what the footprint averages out of them
  float3     facing;     ///< the waves' normal turned to the ray's side
  float      n1, n2;     ///< the indices it goes from and into
};

WaterFace worldWaterFace(PathFrame frame, Hit hit, float3 direction) {
  WaterFace face;
  face.level            = hit.water == kHitSea ? 0.0 : hit.waterLevel;
  face.sea              = worldSeaAt(frame.world, face.level);
  const float3 up       = seaUp(face.sea, hit.pos);
  face.fromAbove        = dot(direction, up) < 0.0;
  face.side             = face.fromAbove ? up : -up;
  const float footprint = hit.coneWidth / max(abs(dot(direction, up)), kMinFootprintCos);
  face.surface          = seaSurfaceAt(face.sea, hit.pos, footprint);
  face.facing           = face.fromAbove ? face.surface.up : -face.surface.up;
  face.n1               = face.fromAbove ? 1.0 : kWaterIor;
  face.n2               = face.fromAbove ? kWaterIor : 1.0;
  return face;
}

/// A path's ray `ray` meets the surface of the planet's water at `hit` (`face`): it reflects or refracts
/// there, by the share the water's surface reflects (Fresnel's, through the waves' normal and a slope drawn
/// from what the footprint averages out), and is then in the water or in the air (g_pathWater). A smooth
/// interface: what it sends on has a weight of 1, as a mirror's. A reflection or a refraction the tilted
/// normal would send to the wrong side of the surface is kept on its side, as the old renderer's
/// faceSided. `pdf`: the density a reflection went its way with (seaReflectionDensity), the MIS partner of
/// the light samples taken off it (worldWaterLights); DIRAC where they couldn't find it (a still surface).
/// @return whether it reflected; a refraction is a clear crossing, whose light the vertex before sampled
bool worldWaterCross(PathFrame frame, Hit hit, WaterFace face, inout RayDesc ray, inout uint seed, out float pdf) {
  float3 normal = face.surface.up;
  if(face.surface.variance > 0.0) {
    float3 along, across;
    orthonormalBasis(normal, along, across);
    const float2 slope = worldSlopeDraw(face.surface.variance, seed);
    normal             = normalize(normal - along * slope.x - across * slope.y);
  }
  float3 facing = face.fromAbove ? normal : -normal;  // toward the ray's side
  if(dot(ray.Direction, facing) >= 0.0)
    facing = face.side;  // a slope steeper than the ray: the level surface's
  const float share = waterFresnel(dot(-ray.Direction, facing), face.n1, face.n2);  // 1 past the critical angle
  const bool  back  = rand(seed) < share;
  float3      dir   = back ? reflect(ray.Direction, facing) : refract(ray.Direction, facing, face.n1 / face.n2);
  // kept to its side of the level surface: a reflection on the ray's, a refraction through it
  if((back && dot(dir, face.side) < 0.0) || (!back && dot(dir, face.side) > 0.0))
    dir -= 2.0 * face.side * dot(dir, face.side);
  dir = normalize(dir);
  if(!back)
    g_pathWater = face.fromAbove ? face.level : kNoWorldWater;
  pdf = DIRAC;
  if(back) {
    const float density = seaReflectionDensity(face.facing, face.surface.variance, -ray.Direction, dir, face.n1, face.n2);
    if(density > 0.0)
      pdf = density;
  }
  ray.Origin    = leaveSurface(hit.pos, back ? face.side : -face.side);
  ray.Direction = dir;
  return back;
}

/// The light a light sample adds off the water's reflection at `hit` (`face`), along a path of
/// `throughput` toward the eye along `toEye`: radiance from `toLight`, its light-sample pdf `pdf` (DIRAC for
/// a point), weighed against the reflected ray that could find it (worldWaterCross; `alone`: none follows,
/// or none meets the light). A light under the surface is the refraction's, which the vertex before sampled.
/// Its shadow ray goes `tMax` far, crossing the water as every one does, and is traced only as often as it
/// can matter to a pixel holding `rest` of light (lightThrough's roulette).
float3 worldWaterLightThrough(PathFrame  frame,
                              Hit        hit,
                              WaterFace  face,
                              float3     toEye,
                              float3     throughput,
                              float3     toLight,
                              float3     radiance,
                              float      pdf,
                              float      tMax,
                              bool       alone,
                              float      rest,
                              inout uint seed) {
  if(pdf == 0.0 || maxChannel(radiance) <= 0.0 || dot(toLight, face.side) <= 0.0)
    return float3(0.0);
  const float density = seaReflectionDensity(face.facing, face.surface.variance, toEye, toLight, face.n1, face.n2);
  if(!(density > 0.0))
    return float3(0.0);
  const float weight = pdf == DIRAC ? 1.0 : (alone ? 1.0 : powerHeuristic(pdf, density)) / pdf;
  float3      light  = throughput * density * radiance * weight;
  const float term   = luminance(light);
  if(term > 0.0 && term < frame.shadowShare * rest) {
    const float chance = contributionTraceChance(term, rest, frame.shadowShare);
    if(rand(seed) >= chance)
      return float3(0.0);
    light /= chance;
  }
  const float3    origin  = leaveSurface(hit.pos, face.side);
  const ShadowRay shadow  = shadowRayFrom(origin, hit.pos, toLight, tMax, kRayFar);
  const float     through = visibility(frame, origin, shadow.direction, shadow.tMax, hit.coneWidth, seed);
  return through > 0.0 ? light * through * worldShadowWater(frame, origin, shadow.direction, shadow.tMax) : float3(0.0);
}

/// The light samples off the water's surface at `hit` (`face`), as any surface's: the environment's, the
/// sun's (what the clouds, the bodies and the air leave of it: sunThroughAt), one of the lights' and one of the emitters', each through the
/// reflection's lobe (worldWaterLightThrough), added to `sample` (addLight: `indirect` brought down to the
/// firefly clamp). The sun's glitter on the waves is found so, as a glossy highlight is, and not only where
/// a reflected ray happens to meet the sun's disk. `last`: no ray leaves the surface after them.
void worldWaterLights(PathFrame frame, Hit hit, WaterFace face, float3 toEye, float3 throughput, bool last, bool indirect, float rest, inout uint seed, inout float3 sample) {
  if(!(face.surface.variance > 0.0))
    return;  // a mirror: only its reflected ray finds a light
  if(environmentLights(frame)) {
    float3       toLight;
    float        pdf;
    const float3 radiance = sampleEnvironment(frame, rand3(seed), toLight, pdf);
    addLight(frame, sample,
             worldWaterLightThrough(frame, hit, face, toEye, throughput, toLight, radiance, pdf, kRayFar, last, rest, seed),
             indirect);
  }
  if(sunOn(frame)) {
    float3 toLight;
    float  pdf;
    const float3 radiance = sampleSun(frame, float2(rand(seed), rand(seed)), toLight, pdf) * sunThroughAt(frame, hit.pos, toLight);
    addLight(frame, sample,
             worldWaterLightThrough(frame, hit, face, toEye, throughput, toLight, radiance, pdf, kRayFar, last, rest, seed),
             indirect);
  }
  if(frame.lightCount > 0) {
    float     chance;
    const int picked = pickLight(frame, hit.pos, face.side, rand(seed), chance);
    if(picked >= 0) {
      float3       toLight;
      float        pdf, tMax;
      const float3 radiance =
          sampleLight(frame.lightProfiles, frame.lights[picked], hit.pos, float2(rand(seed), rand(seed)), toLight, pdf, tMax);
      addLight(frame, sample,
               worldWaterLightThrough(frame, hit, face, toEye, throughput / chance, toLight, radiance, pdf, tMax, true, rest, seed),
               indirect);
    }
  }
  if(frame.emitterCount > 0) {
    float3       toLight;
    float        pdf, tMax;
    const float3 radiance = sampleEmitter(frame, hit.pos, rand3(seed), toLight, pdf, tMax);
    addLight(frame, sample,
             worldWaterLightThrough(frame, hit, face, toEye, throughput, toLight, radiance, pdf, tMax, last, rest, seed), indirect);
  }
}

/// The sun's light on the bodies, on a surface facing it, in the frame's units: the physical sky's sun above
/// its air (they are past it; by night too, while the moon lights the scene) by what the renderer scales it
/// with, or the sun's own light (GpuWorld::bodySun, bodySunlight)
float3 worldBodySunlight(PathFrame frame) {
  const float3 scale = frame.world.bodySunlight.rgb;
  if(frame.world.bodySun.w == 0.0 || frame.sky == nullptr)
    return scale;
  const float radius = g_skyAtmosphere.sunAngularRadius;
  return skySpaceRadiance() * (M_TWO_PI * (1.0 - cos(radius))) * scale;
}

/// What a ray from `origin` along `dir` that leaves the scene sees beyond it: one of the planet's other
/// bodies, lit by the sun, where it meets one, else `sky` (what it saw of the environment). In the physical
/// sky a body stands past the air, in place of the stars, the moon and the sun's disk: the air and the clouds
/// in front of it are seen as ever and it through them (skyInFront, the old renderer's evalWorldSkyBehind),
/// and `starShare` (the stars' share of what is seen, for the sky's guide) goes to 0. Before a backplate of a
/// colour, none is seen.
float3 worldSkyBehind(PathFrame frame, float3 origin, float3 dir, float3 sky, inout float starShare) {
  if(!worldOn(frame) || frame.world.bodyCount == 0u || frame.backgroundColor.w != 0.0)
    return sky;
  const BodyAlong met = worldBodyAlong(frame.world, origin, dir, kRayFar);
  if(met.body < 0)
    return sky;
  const float3 body =
      worldBodyRadiance(frame.world, met.body, origin, dir, met.t, frame.world.bodySun.xyz, sunAngularRadius(frame))
      * worldBodySunlight(frame);
  starShare = 0.0;
  if(frame.sky == nullptr)
    return body;
  float3       through;
  const float3 front = skyInFront(frame.sky, dir, through);
  return front * frame.envColor.rgb * frame.envIntensity + body * through;
}
float3 worldSkyBehind(PathFrame frame, float3 origin, float3 dir, float3 sky) {
  float starShare = 0.0;
  return worldSkyBehind(frame, origin, dir, sky, starShare);
}

#endif
