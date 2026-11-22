// The physical sky's lighting field (the old renderer's env_bake.slang, its PhysicalBruneton case): the
// sky as the scene's origin sees it, without its sun, baked into a lat-long image that the path tracer's
// light samples, rough reflections and blurred background read. The sun is a light of its own, which the
// path tracer samples and the camera sees per ray, so baking it here would light every rough surface
// twice; its disk's colour through the air is published beside the image instead (publishSunDisk).
//
// Three entry points, recorded in order with barriers between them (render/sky.cpp):
//   bake     the image's light, each grid cell's importance (its texels' solid angle times their
//            brightest channel), the meter's sums, and the disk;
//   pyramid  the cells' sums, level by level, to the whole sky's: what a light sample descends by, the
//            path tracer's in place of an image's alias table, so a new sky needs nothing of the CPU;
//   pdf      each texel's alpha, the pdf over solid angle of a light sample toward it: its cell's share
//            of the whole over the cell's solid angle.

#include "nvshaders/constants.h.slang"
#include "nvshaders/functions.h.slang"  // latlongToDir, texelSolidAngle
#include "night_sky.h.slang"
#include "sky_bruneton_functions.h.slang"
#include "sky_bruneton_io.h.slang"
#include "sky_bruneton_radiance.h.slang"
#include "sky_clouds.h.slang"
#include "sky_clouds_air.h.slang"
#include "sky_clouds_io.h.slang"
#include "sky_io.h.slang"

[[vk::binding(0, 0)]] [[vk::image_format("rgba32f")]] RWTexture2D<float4> g_light;

// Set 1 is the sky's set (render/sky.cpp): its tables, its atmosphere and its cloud images
[[vk::binding(0, 1)]] Sampler2D<float3>                       g_transmittance;
[[vk::binding(1, 1)]] Sampler3D<float4>                       g_scattering;
[[vk::binding(2, 1)]] Sampler3D<float4>                       g_singleMie;
[[vk::binding(3, 1)]] Sampler2D<float3>                       g_irradiance;
[[vk::binding(4, 1)]] ConstantBuffer<SkyAtmosphereParameters> g_atmosphere;
[[vk::binding(5, 1)]] Sampler2D<float4>                       g_clouds;
[[vk::binding(6, 1)]] Sampler2D<float4>                       g_cloudsPreview;

[[vk::push_constant]] ConstantBuffer<SkyBakePush> pc;

// The cloud image of the moment, read with a footprint of about a third of a degree whichever it is: the
// full image is four times the preview's size, two mips
float4 sampleClouds(float2 uv)
{
  return pc.cloudPreview != 0 ? g_cloudsPreview.SampleLevel(uv, 0.0F) : g_clouds.SampleLevel(uv, 2.0F);
}

// What the clouds leave of the sun's and the sky's light on the land and the air (the cloud bake's airMain,
// run ahead of this): 1 and 1 for a clear sky
float2 cloudAirShares()
{
  if(pc.clouds == 0 || pc.cloudAir == nullptr)
    return float2(1.0F, 1.0F);
  return pc.cloudAir[0];
}

// The sky along `dir` (the environment's frame), with its clouds over it; `clear` the same without them,
// for the meter (above the horizon nothing else of it depends on them)
float3 evalSky(float3 dir, out float3 clear)
{
  const float  r      = g_atmosphere.bottomRadius + pc.observerAltitude;
  const float2 shares = cloudAirShares();
  float3 sky = evalBrunetonSkyRadiance(g_atmosphere, g_transmittance, g_scattering, g_singleMie, g_irradiance, r, dir,
                                       pc.sunDirection, shares.x);
  // the other body's sky: the moon's at twilight, the sun's twilight once the moon is the light
  if(pc.secondScale > 0.0F)
    sky += pc.secondScale
           * evalBrunetonSkyRadiance(g_atmosphere, g_transmittance, g_scattering, g_singleMie, g_irradiance, r, dir, pc.secondDirection, 1.0F);
  // the night's own glow, which lights a moonless night (the stars and the Milky Way are left to the
  // camera's sky: their light is in the glow's)
  if(pc.nightScale > 0.0F)
  {
    const float3 sunRadiance =
        g_atmosphere.solarIrradiance / (M_PI * g_atmosphere.sunAngularRadius * g_atmosphere.sunAngularRadius) * SUN_RADIANCE_TO_LUMINANCE;
    const float sunY = dot(sunRadiance, float3(0.2126F, 0.7152F, 0.0722F));
    sky += pc.nightScale * sunY * NIGHT_GLOW_ZENITH * nightGlowPath(dir.y, g_atmosphere.bottomRadius) * nightGlowColor()
           * GetTransmittanceToSun(g_atmosphere, g_transmittance, r, dir.y);
  }
  clear = sky;
  if(pc.clouds == 0)
    return sky;
  // Below the horizon the ground is in the way, and what the clouds change is the air in front of it,
  // under their shade; above it, the clouds over the sky
  const float horizonMu = brunetonHorizonMu(g_atmosphere, r);
  if(dir.y <= horizonMu)
  {
    const float3 air = evalBrunetonSkyInScatter(g_atmosphere, g_transmittance, g_scattering, g_singleMie, r, dir, pc.sunDirection);
    return sky - cloudShadeOfClearSky(g_atmosphere, g_transmittance, g_irradiance, r, dir, pc.sunDirection, pc.cloudTop, shares.x, shares.y, air);
  }
  return composeClouds(sky, sampleClouds(cloudImageUv(dir, asin(horizonMu))));
}

// The disk the image leaves out: the solar spectrum through the transmittance along the sun's own path,
// which lives in a table the host never reads back. One value per sun and atmosphere, so one thread.
void publishSunDisk()
{
  SkySunDisk* out = pc.sunDisk;
  // the observer is on the +Y axis, so the sun's zenith cosine is its direction's y
  const float  r     = g_atmosphere.bottomRadius + pc.observerAltitude;
  const float3 toSun = GetTransmittanceToSun(g_atmosphere, g_transmittance, r, pc.sunDirection.y);
  // the disk's radiance: its irradiance over the solid angle it spans, in the sun's factors (upstream's
  // GetSolarRadiance)
  const float3 solarRadiance = g_atmosphere.solarIrradiance / (M_PI * g_atmosphere.sunAngularRadius * g_atmosphere.sunAngularRadius);
  const float  horizonMu     = brunetonHorizonMu(g_atmosphere, r);
  // the clouds between the scene's origin and the sun, for the meter; a light sample takes their shadow
  // where it lands (cloudSunShare)
  float cloudShadow = 1.0F;
  if(pc.clouds != 0 && pc.sunDirection.y > horizonMu)
    cloudShadow = sampleClouds(cloudImageUv(pc.sunDirection, asin(horizonMu))).w;
  const float2 shares   = cloudAirShares();
  out->radiance         = solarRadiance * toSun * SUN_RADIANCE_TO_LUMINANCE;
  out->cosAngularRadius = cos(g_atmosphere.sunAngularRadius);
  out->angularRadius    = g_atmosphere.sunAngularRadius;
  out->horizonMu        = horizonMu;
  out->observerRadius   = r;
  out->cloudShadow      = cloudShadow;
  out->sunlitGround     = shares.x;
  out->cloudPreview     = pc.cloudPreview;
  out->cloudTop         = pc.clouds != 0 ? pc.cloudTop : 0.0F;
  out->cloudSkyShare    = shares.y;
  out->moonRadiance     = solarRadiance * GetTransmittanceToSun(g_atmosphere, g_transmittance, r, pc.moonDirection.y) * SUN_RADIANCE_TO_LUMINANCE;
  if(pc.meter != nullptr)
  {
    pc.meter[SKY_GRID_WIDTH * SKY_GRID_HEIGHT]     = float2(cloudShadow, 1.0F);
    pc.meter[SKY_GRID_WIDTH * SKY_GRID_HEIGHT + 1] = shares;
  }
}

// What a texel of the sky above the horizon gives the meter: the light on a figure standing on a floor
// from the luminance toward `dir` over `area`, the sky on the figure and the floor's bounce of it (2 *
// albedo * cos, the floor's radiance over the lower half). Below the horizon the floor is in the way.
// Only the ratio of the two sums is read (the meter's), so the units are the sky's.
float meterWeight(float3 dir, float area)
{
  return dir.y > 0.0F ? area * (1.0F + 2.0F * SKY_METER_FLOOR_ALBEDO * dir.y) : 0.0F;
}

groupshared float  s_importance[SKY_BAKE_GROUP * SKY_BAKE_GROUP];
groupshared float2 s_meter[SKY_BAKE_GROUP * SKY_BAKE_GROUP];

[shader("compute")]
[numthreads(SKY_BAKE_GROUP, SKY_BAKE_GROUP, 1)]
void bake(uint3 texel: SV_DispatchThreadID, uint3 local: SV_GroupThreadID)
{
  // every texel is inside: the image is whole workgroups
  const uint2  size  = uint2(SKY_BAKE_WIDTH, SKY_BAKE_HEIGHT);
  const float2 uv    = (float2(texel.xy) + 0.5F) / float2(size);
  const float3 dir   = latlongToDir(uv);
  float3       clear = float3(0.0F);
  const float3 color = evalSky(dir, clear);
  g_light[texel.xy]  = float4(color, 0.0F);  // the alpha is the pdf pass's
  if(all(texel.xy == uint2(0, 0)))
    publishSunDisk();

  const float area                               = texelSolidAngle(texel.y, size.x, size.y);
  s_importance[local.y * SKY_BAKE_GROUP + local.x] = area * max(color.r, max(color.g, color.b));
  s_meter[local.y * SKY_BAKE_GROUP + local.x] =
      meterWeight(dir, area) * float2(dot(clear, float3(0.2126F, 0.7152F, 0.0722F)), dot(color, float3(0.2126F, 0.7152F, 0.0722F)));
  GroupMemoryBarrierWithGroupSync();

  // a cell's texels are all in this workgroup: one thread a cell sums them, no atomics, the same sum each time
  if(any(local.xy % SKY_GRID_CELL != 0))
    return;
  float  sum   = 0.0F;
  float2 meter = float2(0.0F);
  for(uint y = 0; y < SKY_GRID_CELL; ++y)
    for(uint x = 0; x < SKY_GRID_CELL; ++x)
    {
      const uint i = (local.y + y) * SKY_BAKE_GROUP + local.x + x;
      sum += s_importance[i];
      meter += s_meter[i];
    }
  const uint2 cell = texel.xy / SKY_GRID_CELL;
  pc.pyramid[cell.y * SKY_GRID_WIDTH + cell.x] = sum;
  if(pc.meter != nullptr)
    pc.meter[cell.y * SKY_GRID_WIDTH + cell.x] = meter;
}

// The pyramid's level `level`: where it begins among SKY_PYRAMID_FLOATS, and its size
uint pyramidLevelStart(uint level)
{
  uint start = 0, w = SKY_GRID_WIDTH, h = SKY_GRID_HEIGHT;
  for(uint l = 0; l < level; ++l)
  {
    start += w * h;
    w = max(w / 2, 1u);
    h = max(h / 2, 1u);
  }
  return start;
}

[shader("compute")]
[numthreads(SKY_PYRAMID_THREADS, 1, 1)]
void pyramid(uint3 thread: SV_GroupThreadID)
{
  uint from = 0, w = SKY_GRID_WIDTH, h = SKY_GRID_HEIGHT;
  for(uint level = 1; level < SKY_PYRAMID_LEVELS; ++level)
  {
    const uint to = from + w * h;
    const uint pw = max(w / 2, 1u), ph = max(h / 2, 1u);
    for(uint i = thread.x; i < pw * ph; i += SKY_PYRAMID_THREADS)
    {
      const uint x = i % pw, y = i / pw;
      // each cell of a level the sum of the cells below it (one row of two where the level below is one high)
      float sum = 0.0F;
      for(uint dy = 0; dy < (h > 1 ? 2u : 1u); ++dy)
        for(uint dx = 0; dx < (w > 1 ? 2u : 1u); ++dx)
          sum += pc.pyramid[from + (y * (h > 1 ? 2 : 1) + dy) * w + x * (w > 1 ? 2 : 1) + dx];
      pc.pyramid[to + i] = sum;
    }
    DeviceMemoryBarrierWithGroupSync();
    from = to;
    w    = pw;
    h    = ph;
  }
}

[shader("compute")]
[numthreads(SKY_BAKE_GROUP, SKY_BAKE_GROUP, 1)]
void pdf(uint3 texel: SV_DispatchThreadID)
{
  const uint2  cell  = texel.xy / SKY_GRID_CELL;
  const float  total = pc.pyramid[SKY_PYRAMID_FLOATS - 1];
  // the cell's band of rows spans this solid angle: the cosines of its edges' polar angles apart
  const float step       = M_PI / float(SKY_GRID_HEIGHT);
  const float solidAngle = (cos(float(cell.y) * step) - cos(float(cell.y + 1) * step)) * (2.0F * M_PI / float(SKY_GRID_WIDTH));
  const float share      = total > 0.0F ? pc.pyramid[cell.y * SKY_GRID_WIDTH + cell.x] / total : 0.0F;
  float4      light      = g_light[texel.xy];
  light.a                = share / solidAngle;
  g_light[texel.xy]      = light;
}
