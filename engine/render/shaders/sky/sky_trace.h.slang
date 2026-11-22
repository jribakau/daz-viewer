// The physical sky as the path tracer sees it (the old renderer's gltf_pathtrace.slang and
// sky_background.h.slang, a level land's): what the camera, a mirror and a narrow lobe see of it per ray
// (the sky through the air from the bake's observer, the clouds over it, the night's glow, the stars, the
// moon's face and the sun's disk through the clouds), the sun's light as the atmosphere colours it, the
// clouds' shadow where its light lands, and a light sample of its lighting field drawn by the field's sums.
// What else reads the field (rough bounces, the blurred background) reads it as any environment's image.
// The sky's frame is the world's: its sun stands where the sun's azimuth puts it, and turning it changes
// nothing.
//
// Read through set 2 (render/sky.cpp's set) and PathFrame::sky (a SkyFrame, render/sky.hpp).
#ifndef FV_SKY_TRACE_H
#define FV_SKY_TRACE_H 1

#include "nvshaders/constants.h.slang"
#include "nvshaders/functions.h.slang"         // luminance
#include "nvshaders/hdr_env_sampling.h.slang"  // environmentCellCoords
#include "night_sky.h.slang"
#include "sky_bruneton_functions.h.slang"
#include "sky_bruneton_io.h.slang"
#include "sky_bruneton_radiance.h.slang"
#include "sky_clouds.h.slang"
#include "sky_clouds_air.h.slang"
#include "sky_clouds_io.h.slang"
#include "sky_io.h.slang"

[[vk::binding(0, 2)]] Sampler2D<float3>                       g_skyTransmittance;
[[vk::binding(1, 2)]] Sampler3D<float4>                       g_skyScattering;
[[vk::binding(2, 2)]] Sampler3D<float4>                       g_skySingleMie;
[[vk::binding(3, 2)]] Sampler2D<float3>                       g_skyIrradiance;
[[vk::binding(4, 2)]] ConstantBuffer<SkyAtmosphereParameters> g_skyAtmosphere;
[[vk::binding(5, 2)]] Sampler2D<float4>                       g_skyClouds;
[[vk::binding(6, 2)]] Sampler2D<float4>                       g_skyCloudsPreview;
[[vk::binding(7, 2)]] Sampler2D<float>                        g_skyCloudShadow;
[[vk::binding(8, 2)]] Sampler2D<float>                        g_skyCloudShafts;

// A lobe whose pdf at the sampled direction is above this, per steradian, is narrower than about a degree:
// three of the lighting field's texels. Still water, polished stone and car paint reflect a sky that
// sharp; their rays see the sky per ray, as a mirror's do (the old renderer's SKY_NARROW_LOBE_PDF).
static const float kSkyNarrowLobePdf = 1000.0;
// The least a star's spot is across, radians: the air's arcminute of seeing
static const float kStarLeastSpread = 2.9e-4;
// A star's spot reaches four of its spread
static const float kStarReach = 4.0;
// Rec. 709's luminance
static const float3 kSkyLuminance = float3(0.2126, 0.7152, 0.0722);
// The least light a share is taken against: under it, the sky is black
static const float kSkyLeastLight = 1e-30;
// A segment shorter than this, km (a micrometre), has no air to march
static const float kSkyLeastAirKm = 1e-9;
// A scene unit is a metre; the sky's are km
static const float kSkyKmPerUnit = 0.001;

// --- the sun, the disk and their light

// The sun's disk above the air, in the sky's units: what SkySunDisk::radiance is before the air
float3 skySpaceRadiance()
{
  return g_skyAtmosphere.solarIrradiance / (M_PI * g_skyAtmosphere.sunAngularRadius * g_skyAtmosphere.sunAngularRadius)
         * SUN_RADIANCE_TO_LUMINANCE;
}

// The sky's light's irradiance on a surface facing it, before the clouds: the disk's radiance over its
// solid angle (the old renderer's makeSkySunLight), the moon's once it is the light (its share in the
// environment's intensity)
float3 skyLightIrradiance(SkyFrame* sky)
{
  const SkySunDisk disk = *sky->sunDisk;
  return disk.radiance * (M_TWO_PI * (1.0 - disk.cosAngularRadius));
}

// What the air leaves of the sky's light on its way to a point of a planet whose vertical there is `up` and
// which stands `heightKm` over the scene's floor along it, against what it leaves at the bake's observer
// (whose light SkySunDisk::radiance is): the sun higher or lower over the point's own horizon, and none past
// the planet's terminator (the old renderer's worldSunThrough, through the scene's air over the planet's
// curve). 1 at the scene's origin.
float3 skySunThroughOver(SkyFrame* sky, float3 up, float heightKm, float3 toLight)
{
  const SkySunDisk disk  = *sky->sunDisk;
  const float      r     = clamp(disk.observerRadius + heightKm, g_skyAtmosphere.bottomRadius, g_skyAtmosphere.topRadius);
  const float3     here  = GetTransmittanceToSun(g_skyAtmosphere, g_skyTransmittance, r, clamp(dot(up, toLight), -1.0, 1.0));
  const float3     there = GetTransmittanceToSun(g_skyAtmosphere, g_skyTransmittance, disk.observerRadius, toLight.y);
  return here / max(there, float3(kSkyLeastLight));
}

// The share of the sky's light the clouds let through to `worldPos`: their shadow on the land (the shadow
// image, baked with the clouds), read where the sun's ray through the place comes up from the ground; past
// that image's edge the wider one's, and past that the land's mean share. 1 under a clear sky.
float cloudSunShare(SkyFrame* sky, float3 worldPos, float3 toLight)
{
  const SkySunDisk disk = *sky->sunDisk;
  if(!(disk.cloudTop > 0.0))
    return 1.0;
  const float3 p         = worldPos * kSkyKmPerUnit;
  const float2 uv        = cloudShadowUv(p, toLight, sky->cloudShadowShift);
  const float2 far       = cloudShaftsUv(p, toLight, sky->cloudShadowShift);
  const float  coarse    = lerp(disk.sunlitGround, g_skyCloudShafts.SampleLevel(far, 0.0), cloudShadowWeight(far));
  return lerp(coarse, g_skyCloudShadow.SampleLevel(uv, 0.0), cloudShadowWeight(uv));
}

// Whether the moon is the sky's light (SkyFrame::toLight's w): the light sample's disk is the moon's then,
// its face the camera's and a mirror's
bool skyLightIsMoon(SkyFrame* sky)
{
  return sky->toLight.w != 0.0;
}

// The sky's light's disk along `dir`, as a light sample finds it: the sun's (none while the moon is the
// light, whose face is drawn instead), black off it and under the horizon, at the sun's strength over the
// atmosphere's
float3 skyLightDisk(SkyFrame* sky, float3 dir)
{
  const SkySunDisk disk = *sky->sunDisk;
  if(sky->toLight.w != 0.0 || dir.y <= disk.horizonMu || dot(dir, sky->toLight.xyz) < disk.cosAngularRadius)
    return float3(0.0);
  return disk.radiance * sky->celestialZ.w;
}

// The moon's face at `p` (across its disk, -1 to 1): its albedo against the mean, the dark maria of the
// near side on its bright highlands and Tycho's bright crater in the south (the old renderer's moonAlbedo)
float moonAlbedo(float2 p)
{
  // the maria's centres and radii: Procellarum, Imbrium, Serenitatis, Tranquillitatis, Crisium,
  // Fecunditatis, Nectaris, Nubium, Humorum, Frigoris
  const float4 maria[10] = {float4(-0.62, 0.12, 0.28, 0.48), float4(-0.3, 0.52, 0.24, 0.22), float4(0.2, 0.47, 0.15, 0.15),
                            float4(0.38, 0.15, 0.18, 0.16),  float4(0.73, 0.32, 0.1, 0.08),  float4(0.6, -0.12, 0.12, 0.15),
                            float4(0.4, -0.3, 0.09, 0.09),   float4(-0.18, -0.32, 0.17, 0.13), float4(-0.5, -0.4, 0.09, 0.09),
                            float4(0.05, 0.78, 0.42, 0.06)};
  float mare = 0.0;
  for(int i = 0; i < 10; ++i)
    mare = max(mare, 1.0 - smoothstep(0.55, 1.0, length((p - maria[i].xy) / maria[i].zw)));
  const float tycho = 1.0 - smoothstep(0.0, 0.06, length(p - float2(-0.12, -0.72)));
  return lerp(1.12, 0.62, mare) + 0.5 * tycho;
}

// The moon along `dir`: its face lit by the sun (Lommel-Seeliger), the phase following from where the two
// stand, its dark side by earthshine, scaled so the disk's mean is its light; as wide as the sun's
float3 moonDisk(SkyFrame* sky, float3 dir)
{
  const float scale = sky->toMoon.w, earthshine = sky->celestialY.w;
  if(!(scale > 0.0) && !(earthshine > 0.0))
    return float3(0.0);
  const SkySunDisk disk = *sky->sunDisk;
  const float3     moon = sky->toMoon.xyz;
  const float      c    = dot(dir, moon);
  if(c < disk.cosAngularRadius || dir.y <= disk.horizonMu)
    return float3(0.0);
  // across the disk as the eye sees it, its up the sky's
  const float sinR  = sqrt(max(1.0 - disk.cosAngularRadius * disk.cosAngularRadius, 1e-12));
  float3      right = cross(moon, float3(0.0, 1.0, 0.0));
  right             = dot(right, right) > 1e-8 ? normalize(right) : float3(1.0, 0.0, 0.0);
  const float3 up   = cross(right, moon);
  const float3 off  = dir - moon * c;
  const float2 p    = float2(dot(off, right), dot(off, up)) / sinR;
  const float  rr   = dot(p, p);
  if(rr >= 1.0)
    return float3(0.0);
  // the face's normal there, toward the eye, and the sun on it
  const float  z      = sqrt(1.0 - rr);
  const float3 normal = right * p.x + up * p.y - moon * z;
  const float3 sun    = sky->toLight.w != 0.0 ? sky->toSecond.xyz : sky->toLight.xyz;
  const float  cosI   = dot(normal, sun);
  const float  shade  = cosI > 0.0 ? cosI / (cosI + z) : 0.0;
  return disk.moonRadiance * moonAlbedo(p) * (scale * shade + earthshine);
}

// --- the night

// The sun's light above the air, luminance alone: the night sky's light is given against it
float sunAboveAirRadiance()
{
  return dot(skySpaceRadiance(), kSkyLuminance);
}

// The night's glow and the Milky Way past it along `dir`, through the air from `r`, against the sky's light
float3 nightSkyLight(SkyFrame* sky, float3 dir, float r)
{
  const float3 v       = float3(dot(dir, sky->celestialX.xyz), dot(dir, sky->celestialY.xyz), dot(dir, sky->celestialZ.xyz));
  const float3 through = GetTransmittanceToSun(g_skyAtmosphere, g_skyTransmittance, r, dir.y);
  const float  glow    = NIGHT_GLOW_ZENITH * nightGlowPath(dir.y, g_skyAtmosphere.bottomRadius);
  return sky->celestialX.w * sunAboveAirRadiance() * through * (glow * nightGlowColor() + NIGHT_GLOW_ZENITH * milkyWay(v));
}

// The stars along `dir`: each a spot as wide as a pixel (or the air's arcminute of seeing), so its light
// lands whole whatever the jitter, dimmed by the air; the camera's and a mirror's alone (their light is in
// the glow's)
float3 starsAlong(SkyFrame* sky, float3 dir, float pixelAngle, float r)
{
  if(!(sky->celestialX.w > 0.0) || sky->stars == nullptr || dir.y <= 0.0)
    return float3(0.0);
  const float3 v     = float3(dot(dir, sky->celestialX.xyz), dot(dir, sky->celestialY.xyz), dot(dir, sky->celestialZ.xyz));
  const float  sigma = max(pixelAngle, kStarLeastSpread);
  const float  reach = 1.0 - 0.5 * (kStarReach * sigma) * (kStarReach * sigma);  // cos of four sigma
  float3       sum   = float3(0.0);
  // only the cells a star within reach can be in: mostly the ray's own, the whole row round a pole
  const NightStarSpan rows = nightStarRowsWithin(v, kStarReach * sigma);
  for(int row = rows.from; row <= rows.to; ++row)
  {
    const NightStarSpan columns = nightStarColumnsWithin(v, row, kStarReach * sigma);
    for(int column = columns.from; column <= columns.to; ++column)
    {
      const NightStarCell cell = sky->starCells[row * NIGHT_STAR_CELLS_RA + (column + NIGHT_STAR_CELLS_RA) % NIGHT_STAR_CELLS_RA];
      for(uint k = 0; k < cell.count; ++k)
      {
        const NightStar star = sky->stars[cell.first + k];
        const float     d    = dot(v, star.direction);
        if(d < reach)
          continue;
        sum += star.light * exp(-2.0 * (1.0 - d) / (2.0 * sigma * sigma));
      }
    }
  }
  if(!any(sum > 0.0))
    return float3(0.0);
  // the spot's light is the star's: its peak its illuminance over the spot's solid angle
  const float  sunIlluminance = sunAboveAirRadiance() * M_PI * g_skyAtmosphere.sunAngularRadius * g_skyAtmosphere.sunAngularRadius;
  const float3 through        = GetTransmittanceToSun(g_skyAtmosphere, g_skyTransmittance, r, dir.y);
  return sky->celestialX.w * sunIlluminance * through * sum / (M_TWO_PI * sigma * sigma);
}

// --- the sky per ray

// The clouds along `dir` as the cloud image holds them for the scene's origin: the texel composeClouds
// lays over what is behind them (the preview's while a drag's holds the clouds of the moment)
float4 cloudsAlong(float3 dir, SkySunDisk disk)
{
  const float2 uv = cloudImageUv(dir, asin(disk.horizonMu));
  return disk.cloudPreview != 0 ? g_skyCloudsPreview.SampleLevel(uv, 0.0) : g_skyClouds.SampleLevel(uv, 0.0);
}

// The physical sky along `dir` without its sun's disk: the air's light from the bake's observer, the other
// body's sky, the night's glow behind the clouds, the clouds' shade on the air below the horizon and the
// clouds over it above, in the sky's units. `cloudsLeave` is what the clouds leave of what is behind them.
float3 skyAlong(SkyFrame* sky, float3 dir, out float cloudsLeave)
{
  const SkySunDisk disk      = *sky->sunDisk;
  const float      r         = disk.observerRadius;
  float3           radiance  = evalBrunetonSkyRadiance(g_skyAtmosphere, g_skyTransmittance, g_skyScattering, g_skySingleMie, g_skyIrradiance,
                                                       r, dir, sky->toLight.xyz, disk.sunlitGround);
  if(sky->toSecond.w > 0.0)
    radiance += sky->toSecond.w
                * evalBrunetonSkyRadiance(g_skyAtmosphere, g_skyTransmittance, g_skyScattering, g_skySingleMie, g_skyIrradiance, r, dir,
                                          sky->toSecond.xyz, 1.0);
  cloudsLeave = 1.0;
  if(sky->celestialX.w > 0.0 && dir.y > disk.horizonMu)
    radiance += nightSkyLight(sky, dir, r);
  if(!(disk.cloudTop > 0.0))
    return radiance;
  if(dir.y <= disk.horizonMu)
  {
    // the ground with its air in front, all of it under the clouds' shade
    const float3 air = evalBrunetonSkyInScatter(g_skyAtmosphere, g_skyTransmittance, g_skyScattering, g_skySingleMie, r, dir, sky->toLight.xyz);
    return radiance - cloudShadeOfClearSky(g_skyAtmosphere, g_skyTransmittance, g_skyIrradiance, r, dir, sky->toLight.xyz, disk.cloudTop,
                                           disk.sunlitGround, disk.cloudSkyShare, air);
  }
  const float4 clouds = cloudsAlong(dir, disk);
  cloudsLeave         = clamp(clouds.w, 0.0, 1.0);
  return composeClouds(radiance, clouds);
}

// What the camera or a mirror sees of the sky along `dir`: the sky and its clouds, and past them the
// stars and the moon's face, dimmed by the clouds in front; the sun's disk too where `withSun` (the
// camera's: an escaped ray's disk is the light's weighed against its sample). `withMoon` false leaves the
// face out: a narrow lobe's while the moon is the light, whose even disk stands for it weighed against its
// light sample (the old renderer's). `starShare` is the stars' share of what is seen, luminance against
// the sky's in front of them (the old renderer's g_skyStars), which the sky's albedo guide is raised by.
float3 skySeen(SkyFrame* sky, float3 dir, float pixelAngle, bool withSun, bool withMoon, out float starShare)
{
  float        leave;
  const float3 radiance = skyAlong(sky, dir, leave);
  starShare             = 0.0;
  if(!(leave > 0.0))
    return radiance;
  const float  r      = (*sky->sunDisk).observerRadius;
  const float3 stars  = starsAlong(sky, dir, pixelAngle, r) * leave;
  float3       behind = float3(0.0);
  if(withMoon)
    behind += moonDisk(sky, dir);
  if(withSun)
    behind += skyLightDisk(sky, dir);
  const float starLight = dot(stars, kSkyLuminance);
  if(starLight > 0.0)
    starShare = saturate(starLight / max(starLight + dot(radiance, kSkyLuminance), kSkyLeastLight));
  return radiance + stars + behind * leave;
}
float3 skySeen(SkyFrame* sky, float3 dir, float pixelAngle, bool withSun, bool withMoon = true)
{
  float starShare;
  return skySeen(sky, dir, pixelAngle, withSun, withMoon, starShare);
}

// What the camera or a mirror sees of the sky along `dir` in front of something past the air (a planet's
// body, seen in place of the stars, the moon and the sun's disk): the sky and its clouds, in the sky's units;
// `through` is what they and the air leave of what is behind them (the old renderer's evalWorldSkyBehind)
float3 skyInFront(SkyFrame* sky, float3 dir, out float3 through)
{
  float        leave;
  const float3 radiance = skyAlong(sky, dir, leave);
  through               = float3(0.0);
  if(leave > 0.0)
    through = leave * GetTransmittanceToSun(g_skyAtmosphere, g_skyTransmittance, (*sky->sunDisk).observerRadius, dir.y);
  return radiance;
}

// --- the air between the camera and what it sees (the old renderer's evalAerialPerspective, a level land's)

// The air along the segment from `eye` to `point` (the world's frame, scene units), marched through the
// atmosphere (aerial_perspective.h.slang) from the eye's height: the bake's observer stands on the scene's
// floor `floorY`, and the eye as high over it as it stands (the old renderer's
// aerialPerspectiveEyeAltitudeKm); a metre of the scene `airScale` metres of air (aerialPerspectiveScale: a
// backdrop's land counts its air several times over, its height with it). What it adds is in the sky's units; under the clouds the sums take their
// shade at the scene's origin, a haze's glow the share of the distant air the sun still reaches, and the
// sun's one-sample estimate is left clear, for the caller to shadow where its point stands.
AerialMarch skyAirBefore(SkyFrame* sky, float3 eye, float floorY, float3 point, float2 u, float airScale = 1.0)
{
  const float3 displacement = (point - eye) * (kSkyKmPerUnit * airScale);
  // a surface the eye stands on has no air in front of it (and no direction to march along)
  if(dot(displacement, displacement) < kSkyLeastAirKm * kSkyLeastAirKm)
    return noAerialMarch();
  const SkySunDisk disk      = *sky->sunDisk;
  const float      eyeKm     = sky->observerAltitude + max(eye.y - floorY, 0.0) * (kSkyKmPerUnit * airScale);
  const float3     observer  = float3(0.0, g_skyAtmosphere.bottomRadius + eyeKm, 0.0);
  const float      skyRadius = skyEyeRadius(g_skyAtmosphere, disk.observerRadius, eyeKm, airScale);
  AerialMarch      march     = marchAerialPerspective(g_skyAtmosphere, g_skyTransmittance, g_skyScattering, g_skySingleMie,
                                                      g_skyIrradiance, observer, skyRadius, displacement, sky->toLight.xyz, u);
  march.inScatter -= march.sunInScatter * (1.0 - disk.cloudShadow) + march.glow * (1.0 - disk.sunlitGround);
  march.sunInScatter *= disk.cloudShadow;
  march.glow *= disk.sunlitGround;
  // spectral radiance at three wavelengths, as the bake converts the sky's
  march.inScatter *= SKY_RADIANCE_TO_LUMINANCE;
  march.sunInScatter *= SKY_RADIANCE_TO_LUMINANCE;
  march.sunEstimate *= SKY_RADIANCE_TO_LUMINANCE;
  march.glow *= SKY_RADIANCE_TO_LUMINANCE;
  return march;
}

// --- a light sample of the lighting field

// The largest float below 1: a uniform kept under it
static const float kSkyBelowOne = 0.99999994;

// A direction drawn by the field's sums: down the pyramid from the whole sky to a cell of the grid, each
// step a child by its share (one row of two from the top, the grid being twice as wide as it is high, two
// by two after), then evenly over the cell's solid angle (environmentCellCoords). Its pdf over solid angle
// is the field image's alpha where it lands (sky_bake.slang's pdf pass).
float2 sampleSkyField(SkyFrame* sky, float3 xi, out float3 toLight)
{
  float* sums = sky->pyramid;
  uint   starts[SKY_PYRAMID_LEVELS];
  uint   at = 0;
  for(uint l = 0; l < SKY_PYRAMID_LEVELS; ++l)
  {
    starts[l] = at;
    at += max(SKY_GRID_WIDTH >> l, 1u) * max(SKY_GRID_HEIGHT >> l, 1u);
  }
  uint  x = 0, y = 0;
  float u = xi.x;
  for(int l = SKY_PYRAMID_LEVELS - 2; l >= 0; --l)
  {
    const uint w  = max(SKY_GRID_WIDTH >> l, 1u);
    const uint h  = max(SKY_GRID_HEIGHT >> l, 1u);
    const uint ky = h > max(SKY_GRID_HEIGHT >> (l + 1), 1u) ? 2u : 1u;  // two rows of children, or one
    const uint x0 = 2 * x, y0 = ky * y;
    float      weights[4];
    float      total = 0.0;
    for(uint i = 0; i < 4; ++i)
    {
      weights[i] = i / 2 < ky ? sums[starts[l] + (y0 + i / 2) * w + x0 + i % 2] : 0.0;
      total += weights[i];
    }
    uint pick = 0;
    if(total > 0.0)
    {
      const float t     = u * total;
      float       edge  = 0.0;
      float       start = 0.0;
      for(uint i = 0; i < 4; ++i)
      {
        if(weights[i] > 0.0)
        {
          pick  = i;
          start = edge;
          if(t < edge + weights[i])
            break;
        }
        edge += weights[i];
      }
      u = clamp((t - start) / weights[pick], 0.0, kSkyBelowOne);
    }
    x = x0 + pick % 2;
    y = y0 + pick / 2;
  }
  return environmentCellCoords(y * SKY_GRID_WIDTH + x, xi.yz, SKY_GRID_WIDTH, SKY_GRID_HEIGHT, toLight);
}

#endif  // FV_SKY_TRACE_H
