// The rain pass (render/rain_pass.*, the old renderer's rain.slang and rain_shelter.slang): the drops in the
// air, each a streak its fall makes over the shutter, drawn over the light the develop pass takes, so a still
// keeps them sharp and the moving view doesn't smear them. A drop shows the world round it, mostly what lies
// behind it, as a wide lens would (Garg and Nayar 2006): its light is the environment's mean round the way
// the eye looks through it, and the sun's where it is backlit (rainSunPhase). How much of a pixel a streak
// covers is the time the drop spends over it: its diameter over the streak's length.
//
// Entry points: rainShelter, the height of the first surface a drop falling meets over a square of the ground
// round the camera (none falls under a roof, a tree or a figure; every surface stops it, cut-outs whole);
// rainDepth, how far what the camera sees is at each pixel (a drop behind the scene is hidden); rainLight, the
// light table; rainCull and rainSplash, the drops and the splashes' droplets drawn this frame; rainVertex and
// rainFragment, their streaks over the overlay; rainCompose, the light with the overlay over it.

#include "camera_ray.h"
#include "shader_io.h"
#include "rain.h"
#include "rain_io.h"
#include "selection.h"  // selectionStops: what the depth pass's ray stops at, as a pick's
#include "nvshaders/functions.h.slang"         // getSphericalUv, quatRotateInverse
#include "nvshaders/tonemap_functions.h.slang"  // toLinear

[[vk::binding(0, 0)]] RaytracingAccelerationStructure          g_tlas;
[[vk::binding(1, 0)]] Sampler2D                                g_environment;
[[vk::binding(2, 0)]] [format("rgba16f")] RWTexture2D<float4>  g_overlay;    // the streaks, premultiplied
[[vk::binding(3, 0)]] [format("rgba32f")] RWTexture2D<float4>  g_light;      // the still's light
[[vk::binding(4, 0)]] RWTexture2D<float4>                      g_denoised;   // Ray Reconstruction's
[[vk::binding(5, 0)]] [format("rgba32f")] RWTexture2D<float4>  g_composite;  // the light with the rain over it
[[vk::binding(0, 1)]] Sampler2D                                g_textures[];  // the scene's (scene_textures.hpp)
[[vk::push_constant]] ConstantBuffer<RainPush>                 g_push;

// Every instance's mask bit, and past anything in a scene, metres
static const uint  kAllInstances = 0xFF;
static const float kRayFar       = 1e30;
// the light table's directions round each texel (a Fibonacci spiral over the disk, cosine-weighted), the
// golden angle, and the environment's level whose texels are a few degrees across
static const float kGoldenAngle   = 2.39996323;
static const float kLightLevelOf  = 128.0;
static const float kPi            = 3.14159265;
static const float kTwoPi         = 6.28318531;
// what a drop shows: of the environment behind it, and reflected from in front
static const float kRainThrough = 0.9;
static const float kRainFront   = 0.06;
// a drop nearer the eye than half the nearest drawn, at either end, isn't drawn
static const float kRainNearShare = 0.5;
// a streak's axis of no length, pixels
static const float kRainNoLength = 1e-3;
// a ray this close to level never meets the floor
static const float kRainGrazing = 1e-6;

// --- the shelter map

[shader("compute")]
[numthreads(16, 16, 1)]
void rainShelter(uint3 id: SV_DispatchThreadID)
{
  if(id.x >= uint(kRainShelterSize) || id.y >= uint(kRainShelterSize))
    return;
  RainFrame*   f   = g_push.frame;
  const float2 h   = f->shelterCentre + ((float2(id.xy) + 0.5) / float(kRainShelterSize) - 0.5) * kRainShelterExtent;
  const float  top = f->shelterTop;
  RayDesc      ray = {};
  ray.Origin       = float3(h.x + f->shear.x * top, top, h.y + f->shear.y * top);
  ray.Direction    = normalize(float3(-f->shear.x, -1.0, -f->shear.y));
  ray.TMin         = 0.0;
  ray.TMax         = kRayFar;
  RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
  query.TraceRayInline(g_tlas, RAY_FLAG_NONE, kAllInstances, ray);
  while(query.Proceed())
  {
  }
  float height = kRainShelterOpen;
  if(query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    height = ray.Origin.y + ray.Direction.y * query.CommittedRayT();
  f->shelter[id.y * uint(kRainShelterSize) + id.x] = height;
}

// --- how far what the camera sees is

float2 texCoordOf(GpuPart part, uint index)
{
  return float2(part.texCoords[index * 2], part.texCoords[index * 2 + 1]);
}

// How opaque a candidate triangle is where the ray meets it: its base colour's alpha at its finest level,
// against its cut-off for a mask (selection.slang's opacityAt, but for a weave's turn with the view)
float opacityOf(RainFrame* f, uint partIndex, uint primitive, float2 b)
{
  const GpuPart     part     = f->parts[partIndex];
  const GpuMaterial material = f->materials[part.material];
  if(material.alpha == kAlphaOpaque)
    return 1.0;
  const uint  first = primitive * 3;
  const uint3 tri   = uint3(part.indices[first], part.indices[first + 1], part.indices[first + 2]);
  float2      uv    = float2(0.0);
  if(part.texCoords != nullptr)
    uv = texCoordOf(part, tri.x) * (1.0 - b.x - b.y) + texCoordOf(part, tri.y) * b.x + texCoordOf(part, tri.z) * b.y;
  float alpha = 1.0;
  if(material.baseColorTexture.image != kNoTexture)
  {
    const GpuTexture t    = material.baseColorTexture;
    const float      c    = cos(t.rotation), s = sin(t.rotation);
    const float2x2   move = float2x2(c * t.scale.x, s * t.scale.y, -s * t.scale.x, c * t.scale.y);
    alpha                 = g_textures[NonUniformResourceIndex(t.image)].SampleLevel(mul(move, uv) + t.offset, 0.0).a;
  }
  alpha = saturate(material.baseColor.a * alpha);
  if(material.alpha == kAlphaMask)
    return alpha >= material.alphaCutoff ? 1.0 : 0.0;
  return alpha;
}

[shader("compute")]
[numthreads(16, 16, 1)]
void rainDepth(uint3 id: SV_DispatchThreadID)
{
  RainFrame* f     = g_push.frame;
  const uint2 pixel = uint2(id.x, id.y + g_push.firstRow);  // its band's rows, from its first
  if(pixel.x >= g_push.width || pixel.y >= g_push.height)
    return;
  RayDesc ray   = {};
  ray.Origin    = f->eye.xyz;
  ray.Direction = cameraRayDirection(f->forward.xyz, f->right.xyz, f->up.xyz, float2(pixel) + 0.5, f->viewport);
  ray.TMin      = 0.0;
  ray.TMax      = kRayFar;
  float t       = kRayFar;
  if(f->parts != nullptr)
  {
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(g_tlas, RAY_FLAG_NONE, kAllInstances, ray);
    while(query.Proceed())
    {
      const uint partIndex = query.CandidateInstanceID() + query.CandidateGeometryIndex();
      if(selectionStops(opacityOf(f, partIndex, query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics())))
        query.CommitNonOpaqueTriangleHit();
    }
    if(query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
      t = query.CommittedRayT();
  }
  // the floor, or its water's surface
  if(f->groundHeight > kRainShelterOpen * 0.5 && ray.Origin.y > f->groundHeight && ray.Direction.y < -kRainGrazing)
    t = min(t, (f->groundHeight - ray.Origin.y) / ray.Direction.y);
  f->depth[pixel.y * g_push.width + pixel.x] = t * dot(ray.Direction, f->forward.xyz);  // along the view
}

// --- the light table

// The direction at the middle of the table's texel `uv`, as getSphericalUv maps it
float3 rainLightDirection(float2 uv)
{
  const float theta = (uv.x - 0.5) * kTwoPi;
  const float gamma = (uv.y - 0.5) * kPi;
  return float3(cos(gamma) * cos(theta), -sin(gamma), cos(gamma) * sin(theta));
}

// The cosine-weighted mean of the environment round each of the table's directions: what a drop seen that
// way shows of it, before the share it lets through. A workgroup a texel, a direction a thread.
groupshared float3 s_lightSum[kRainLightGroup];

[shader("compute")]
[numthreads(kRainLightGroup, 1, 1)]
void rainLight(uint3 group: SV_GroupID, uint3 thread: SV_GroupThreadID)
{
  const uint texel = group.x;
  RainFrame* f     = g_push.frame;
  const PathFrame pf = f->pathFrame[0];
  if(texel >= uint(kRainLightWidth * kRainLightHeight))
    return;
  const float2 uv = (float2(float(texel % uint(kRainLightWidth)), float(texel / uint(kRainLightWidth))) + 0.5)
                    / float2(kRainLightWidth, kRainLightHeight);
  const float3 n = rainLightDirection(uv);
  const float3 t = normalize(abs(n.y) < 0.99 ? cross(float3(0.0, 1.0, 0.0), n) : cross(float3(1.0, 0.0, 0.0), n));
  const float3 b = cross(n, t);
  uint         width, height, levels;
  g_environment.GetDimensions(0, width, height, levels);
  const float  level = clamp(log2(float(max(width, 1u)) / kLightLevelOf), 0.0, float(max(levels, 1u) - 1u));
  const uint   k     = thread.x;
  const float  r     = sqrt((float(k) + 0.5) / float(kRainLightGroup));
  const float  phi   = float(k) * kGoldenAngle;
  const float3 dir   = t * (r * cos(phi)) + b * (r * sin(phi)) + n * sqrt(max(1.0 - r * r, 0.0));
  // an environment of one colour, no image: that colour all round
  s_lightSum[k] = pf.envColor.w != 0.0 ? g_environment.SampleLevel(getSphericalUv(quatRotateInverse(pf.envRotation, dir)), level).rgb
                                       : float3(1.0);
  GroupMemoryBarrierWithGroupSync();
  for(uint stride = kRainLightGroup / 2; stride > 0u; stride >>= 1u)
  {
    if(k < stride)
      s_lightSum[k] += s_lightSum[k + stride];
    GroupMemoryBarrierWithGroupSync();
  }
  if(k == 0u)
    f->light[texel] = float4(s_lightSum[0] * pf.envColor.rgb * (pf.envIntensity / float(kRainLightGroup)), 0.0);
}

// The table at direction `dir`, bilinear (round in longitude)
float3 rainLightAt(RainFrame* f, float3 dir)
{
  const float2 uv = getSphericalUv(dir) * float2(kRainLightWidth, kRainLightHeight) - 0.5;
  const int2   i  = int2(floor(uv));
  const float2 w  = uv - float2(i);
  const int    y0 = clamp(i.y, 0, kRainLightHeight - 1);
  const int    y1 = clamp(i.y + 1, 0, kRainLightHeight - 1);
  const int    x0 = (i.x + kRainLightWidth) % kRainLightWidth;
  const int    x1 = (i.x + 1 + kRainLightWidth) % kRainLightWidth;
  const float3 a  = lerp(f->light[y0 * kRainLightWidth + x0].rgb, f->light[y0 * kRainLightWidth + x1].rgb, w.x);
  const float3 c  = lerp(f->light[y1 * kRainLightWidth + x0].rgb, f->light[y1 * kRainLightWidth + x1].rgb, w.x);
  return lerp(a, c, w.y);
}

// --- the drops

// What the sun gives a surface facing it, under the physical sky the disk's through the air and the clouds
// over the scene; none while it is off
float3 rainSunLight(PathFrame pf)
{
  if(pf.sunIrradiance.w == 0.0)
    return float3(0.0);
  float3 sun = pf.sunIrradiance.rgb;
  if(pf.sky != nullptr)
  {
    const SkySunDisk disk = *pf.sky->sunDisk;
    sun *= disk.radiance * (kTwoPi * (1.0 - disk.cosAngularRadius)) * disk.cloudShadow;
  }
  return sun;
}

// Where a point is on screen, pixels from the light's top left, and its distance along the view; `w` false
// behind the eye
float3 rainScreen(RainFrame* f, float3 p, out bool seen)
{
  const float3 d = p - f->eye.xyz;
  const float  z = dot(d, f->forward.xyz);
  seen           = z > 0.0;
  const float2 ndc = float2(dot(d, f->right.xyz) / dot(f->right.xyz, f->right.xyz), -dot(d, f->up.xyz) / dot(f->up.xyz, f->up.xyz))
                     / max(z, 1e-6);
  return float3((ndc * 0.5 + 0.5) * f->viewport, z);
}

// A drop's streak from `p0` (where it was as the shutter opened) to `p1` (where it is), `dropM` metres
// across, `streak` metres of travel: on screen, faint ones at a chance (keyed `key`) and that much stronger,
// lit, and counted into the draw
void rainEmit(RainFrame* f, PathFrame pf, float3 p0, float3 p1, float dropM, float streak, uint key)
{
  bool         seen0, seen1;
  const float3 s0 = rainScreen(f, p0, seen0);
  const float3 s1 = rainScreen(f, p1, seen1);
  if(s0.z < kRainNearShare * f->minDistance || s1.z < kRainNearShare * f->minDistance)
    return;
  // off screen: both ends past the same edge
  if((s0.x < 0.0 && s1.x < 0.0) || (s0.x > f->viewport.x && s1.x > f->viewport.x) || (s0.y < 0.0 && s1.y < 0.0)
     || (s0.y > f->viewport.y && s1.y > f->viewport.y))
    return;
  // its width at either end, pixels, and the time it spends over a point of its streak
  const float width0 = dropM * f->focal / s0.z;
  const float width1 = dropM * f->focal / s1.z;
  float       along  = dropM / (streak + dropM);
  // a faint one at a chance, stronger for it
  const float coverage = along * min(max(width0, width1), 1.0);
  if(coverage < f->minCoverage)
  {
    const float chance = coverage / f->minCoverage;
    if(rainUnit(key) >= chance)
      return;
    along /= chance;
  }
  // its light: the environment round the way through it (most of it lets through, a little it reflects
  // from in front), and the sun's where it shines through
  const float3 view = normalize(p1 - f->eye.xyz);
  float3       lit  = kRainThrough * rainLightAt(f, view) + kRainFront * rainLightAt(f, -view);
  lit += rainSunLight(pf) * rainSunPhase(dot(pf.toSun.xyz, view));

  uint at = 0u;
  InterlockedAdd(f->drawArgs[1], 1u, at);
  if(at >= kRainMostStreaks)
    return;
  RainStreak s     = {};
  s.ends           = float4(s0.xy, s1.xy);
  s.depth          = float4(s0.z, 0.0, s1.z, 0.0);
  s.light          = float4(lit * f->lightScale, along);
  s.width          = float4(width0, width1, 0.0, 0.0);
  f->streaks[at]   = s;
}

// Each of a cell's slots once: the drop there if it has one, it falls here (no shelter over it), it is
// within reach and on screen; lit, and counted into the draw. A faint drop is drawn at a chance of its
// coverage over minCoverage and that much stronger, which keeps the rain's look and draws a fraction of them.
[shader("compute")]
[numthreads(kRainCullGroup, 1, 1)]
void rainCull(uint3 group: SV_GroupID, uint3 thread: SV_GroupThreadID)
{
  RainFrame* f    = g_push.frame;
  const uint slot = group.x * kRainCullGroup + thread.x;
  if(slot >= f->slotCount || group.y >= f->cellCount)
    return;
  const int4     cell = f->cells[group.y];
  const RainDrop d    = rainDropAt(cell.xyz, slot, f->cellSize, f->shear, f->eye.w, f->chance, f->seed, f->rate);
  if(d.present == 0)
    return;
  // under a roof, a tree or a figure: no rain falls there
  const int texel = rainShelterTexel(d.position, f->shear, f->shelterCentre);
  if(texel >= 0 && d.position.y < f->shelter[texel])
    return;
  const float distance = length(d.position - f->eye.xyz);
  if(distance < f->minDistance || distance > f->maxDistance)
    return;
  const float3 velocity = float3(f->wind.x, -d.speed, f->wind.y);
  const float3 p1       = d.position;
  const float3 p0       = p1 - velocity * f->shutter;
  rainEmit(f, f->pathFrame[0], p0, p1, d.diameter * 1e-3, length(velocity) * f->shutter,
           rainHash((uint(cell.x) * kRainHashX) ^ (uint(cell.y) * kRainHashY) ^ (uint(cell.z) * kRainHashZ) ^ 0x5bd1e995U) + slot * kRainGolden);
}

// The splashes where the drops land: each of a splash cell's slots once, a splash at a time at the slot's
// chance, on the first surface the shelter map holds there or the floor; its droplets thrown up and out,
// each the streak its flight makes over the shutter
[shader("compute")]
[numthreads(kRainCullGroup, 1, 1)]
void rainSplash(uint3 group: SV_GroupID, uint3 thread: SV_GroupThreadID)
{
  RainFrame* f    = g_push.frame;
  const uint slot = group.x * kRainCullGroup + thread.x;
  if(slot >= f->splashSlots)
    return;
  const int2  id  = int2(int(group.y % uint(kRainSplashCells)), int(group.y / uint(kRainSplashCells))) - int2(kRainSplashCells / 2);
  const int2  at  = int2(floor(f->splashCentre / kRainSplashCell)) + id;
  const uint  key = rainHash((uint(at.x) * kRainHashX) ^ (uint(at.y) * kRainHashY) ^ (slot * kRainHashZ) ^ kRainSplashSalt);
  const float t   = f->eye.w / kRainSplashLife + rainUnit(key);
  const float n   = floor(t);
  const uint  now = rainHash(key + uint(int(n)) * kRainGolden);
  if(rainUnit(now) >= f->splashChance)
    return;
  const float  age = (t - n) * kRainSplashLife;
  const float2 h   = (float2(at) + float2(rainUnit(now + 1U), rainUnit(now + 2U))) * kRainSplashCell;
  // where it lands: the first surface down its slant, or the floor
  const int texel  = rainShelterTexelAt(h, f->shelterCentre);
  float     height = texel >= 0 ? f->shelter[texel] : kRainShelterOpen;
  if(height <= kRainShelterOpen * 0.5)
    height = f->groundHeight;
  if(height <= kRainShelterOpen * 0.5)
    return;
  const float3 impact = float3(h.x + f->shear.x * height, height, h.y + f->shear.y * height);
  if(length(impact - f->eye.xyz) > f->splashReach)
    return;
  const PathFrame pf = f->pathFrame[0];
  for(uint k = 0U; k < uint(kRainSplashDroplets); ++k)
  {
    const RainSplashDroplet d  = rainSplashDroplet(now, k);
    const float3            p1 = rainSplashAt(impact, d.velocity, age);
    if(p1.y < impact.y)
      continue;  // back down
    const float3 p0 = rainSplashAt(impact, d.velocity, max(age - f->shutter, 0.0));
    rainEmit(f, pf, p0, p1, d.diameter * 1e-3, length(p1 - p0), now + k * 0x27d4eb2dU);
  }
}

// --- the streaks over the overlay

struct RainVertexOut
{
  float4                 position : SV_Position;
  noperspective float    across : TEXCOORD0;    // pixels from the streak's axis
  noperspective float    halfCore : TEXCOORD1;  // half the streak's drawn width, at least half a pixel
  nointerpolation float3 light : TEXCOORD2;     // the drop's light
  noperspective float    coverage : TEXCOORD3;  // the share of a pixel on its axis it covers over the shutter
  noperspective float    depth : TEXCOORD4;     // its distance along the view
};

RainVertexOut rainCulled()
{
  RainVertexOut o = {};
  o.position      = float4(2.0, 2.0, 2.0, 1.0);  // outside the clip volume: nothing is drawn
  return o;
}

// Six corners a drop rainCull kept: its streak from where it was when the shutter opened to where it is, as
// a quad along it on screen, half a pixel wider than the drop each side for its edge
[shader("vertex")]
RainVertexOut rainVertex(uint vertexId: SV_VertexID, uint instanceId: SV_InstanceID)
{
  RainFrame* f = g_push.frame;
  if(instanceId >= kRainMostStreaks)
    return rainCulled();
  const RainStreak st    = f->streaks[instanceId];
  const float2     s0    = st.ends.xy;
  const float2     s1    = st.ends.zw;
  const float2     along = s1 - s0;
  const float      len   = length(along);
  const float2     axis  = len > kRainNoLength ? along / len : float2(0.0, 1.0);
  const float2     side  = float2(-axis.y, axis.x);
  // corners: (end, side) per triangle pair
  const uint   corner     = vertexId % 6u;
  const bool   atEnd      = corner == 1u || corner == 4u || corner == 5u;
  const float  toward     = (corner == 2u || corner == 3u || corner == 5u) ? 1.0 : -1.0;
  const float  dropPixels = atEnd ? st.width.y : st.width.x;
  const float  halfCore   = 0.5 * max(dropPixels, 1.0);
  const float  halfWidth  = halfCore + 0.5;
  const float2 s          = (atEnd ? s1 + axis * halfCore : s0 - axis * halfCore) + side * (toward * halfWidth);
  RainVertexOut o         = {};
  o.position              = float4(s / f->viewport * 2.0 - 1.0, 0.5, 1.0);
  o.across                = toward * halfWidth;
  o.halfCore              = halfCore;
  o.light                 = st.light.rgb;
  o.coverage              = st.light.a * min(dropPixels, 1.0);
  o.depth                 = atEnd ? st.depth.z : st.depth.x;
  return o;
}

// A streak's pixel: covered across its width (a pixel's soft edge), and hidden where the scene is nearer
// than the drop
[shader("fragment")]
float4 rainFragment(RainVertexOut i) : SV_Target0
{
  RainFrame* f     = g_push.frame;
  const int2 pixel = int2(i.position.xy);
  if(f->depth[pixel.y * int(g_push.width) + pixel.x] < i.depth)
    discard;
  const float a = i.coverage * saturate(i.halfCore + 0.5 - abs(i.across));
  return float4(i.light * a, a);
}

// --- the light with the rain over it

[shader("compute")]
[numthreads(16, 16, 1)]
void rainCompose(uint3 id: SV_DispatchThreadID)
{
  if(id.x >= g_push.width || id.y >= g_push.height)
    return;
  const float  share = g_push.lightShare;
  const float3 light = share >= 1.0 ? g_light[id.xy].rgb : share <= 0.0 ? g_denoised[id.xy].rgb : lerp(g_denoised[id.xy].rgb, g_light[id.xy].rgb, share);
  const float4 rain  = g_overlay[id.xy];
  g_composite[id.xy] = float4(light * (1.0 - rain.a) + rain.rgb, 1.0);
}
