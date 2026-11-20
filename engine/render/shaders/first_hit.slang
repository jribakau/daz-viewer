// The first image's first step: each pixel's camera ray, its first hit shaded flat. The hit's normal
// and base colour under the sun's direction and a little ambient; the ground's plane, faded out about
// the scene; the environment where nothing is hit, as the background the app asks for (the studio,
// blurred). No noise and no denoiser: it proves the camera, the acceleration structures, the part
// table and the scene's surroundings. The picture is developed as the path tracer's will be:
// exposure, the look's tone map (display.h.slang), sRGB's encoding, and the frame guide over it.

#include "display.h.slang"
#include "first_hit_io.h"
#include "nvshaders/functions.h.slang"    // getSphericalUv, quatRotateInverse
#include "nvshaders/sample_blur.h.slang"  // smoothHDRBlur

[[vk::binding(0, 0)]] RaytracingAccelerationStructure g_tlas;
[[vk::binding(1, 0)]] RWTexture2D<float4>             g_output;
[[vk::binding(2, 0)]] Sampler2D                       g_environment;
[[vk::push_constant]] ConstantBuffer<FirstHitPush>    g_push;

static const float kAmbient = 0.25;  // the share of the base colour seen where the light doesn't reach
// The frame guide, as the app draws it over the view (Viewport.svelte's .gate): the view outside the
// frame dimmed to this share, and the frame's outline white at this opacity, a pixel wide
static const float kGuideOutside      = 0.55;
static const float kGuideOutline      = 0.55;
static const float kGuideOutlineWidth = 1.0;  // pixels, as the app's 1px border
// The ground's fade (ground.h.slang's groundFadeWeight): whole over this share of the disk's radius,
// then falling linearly to nothing at its edge, as the three.js app's floor disk was drawn
static const float kGroundFadeWhole = 0.55;
// A ray this close to level never meets the ground
static const float kGroundGrazing = 1e-6;

// The frame guide over a pixel's encoded colour
float3 frameGuide(FirstHitFrame frame, float3 color, uint2 pixel)
{
  const float4 rect = frame.frameRect;
  if(rect.z >= 1.0 && rect.w >= 1.0)
    return color;  // no frame
  const float2 lo = rect.xy * float2(frame.size), hi = (rect.xy + rect.zw) * float2(frame.size);
  const float2 p  = float2(pixel) + 0.5;
  if(any(p < lo - kGuideOutlineWidth) || any(p > hi + kGuideOutlineWidth))
    return color * kGuideOutside;
  if(any(p < lo) || any(p > hi))
    return lerp(color * kGuideOutside, float3(1.0), kGuideOutline);  // over the dimming, as CSS paints an outline
  return color;
}

// The environment's light from `direction`, its image `blur`red (0 sharp), as the old renderer reads it
float3 environment(FirstHitFrame frame, float3 direction, float blur)
{
  if(frame.envColor.w == 0.0)
    return frame.envColor.rgb * frame.envIntensity;
  const float2 uv    = getSphericalUv(quatRotateInverse(frame.envRotation, direction));
  const float3 light = blur > 0.0 ? smoothHDRBlur(g_environment, uv, blur).rgb : g_environment.SampleLevel(uv, 0.0).rgb;
  return light * frame.envIntensity;
}

// What is seen where nothing is hit
float3 background(FirstHitFrame frame, float3 direction)
{
  return frame.backgroundColor.w != 0.0 ? frame.backgroundColor.rgb : environment(frame, direction, frame.envBlur);
}

// How much of the ground there is at `p`: its share of the fade disk (1 everywhere without one)
float groundShare(FirstHitFrame frame, float3 p)
{
  if(frame.ground.w <= 0.0)
    return 1.0;
  const float d = length(p.xz - frame.ground.yz) / frame.ground.w;
  return saturate((1.0 - d) / (1.0 - kGroundFadeWhole));
}

// Where a ray from above the ground meets it before `tMax`, or -1
float groundCrossing(FirstHitFrame frame, RayDesc ray, float tMax)
{
  const float height = frame.ground.x;
  if(frame.groundColor.w == 0.0 || ray.Origin.y <= height || abs(ray.Direction.y) <= kGroundGrazing)
    return -1.0;
  const float t = (height - ray.Origin.y) / ray.Direction.y;
  return t > 0.0 && t < tMax ? t : -1.0;
}

// Flat shading: a base colour under the sun's direction and the ambient
float3 shade(FirstHitFrame frame, float3 baseColor, float3 normal)
{
  const float diffuse = max(dot(normal, frame.toSun.xyz), 0.0);
  return baseColor * (kAmbient + (1.0 - kAmbient) * diffuse);
}

float3 vertex3(float* base, uint index)
{
  return float3(base[index * 3], base[index * 3 + 1], base[index * 3 + 2]);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint3 id: SV_DispatchThreadID)
{
  const FirstHitFrame frame = g_push.frame[0];
  if(id.x >= frame.size.x || id.y >= frame.size.y)
    return;

  const float2 ndc = (float2(id.xy) + 0.5) / float2(frame.size) * 2.0 - 1.0;
  RayDesc      ray;
  ray.Origin    = frame.eye.xyz;
  ray.TMin      = 0.0;
  ray.Direction = normalize(frame.forward.xyz + ndc.x * frame.right.xyz - ndc.y * frame.up.xyz);
  ray.TMax      = 1e30;

  RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
  query.TraceRayInline(g_tlas, RAY_FLAG_NONE, 0xFF, ray);
  while(query.Proceed())
  {
  }

  float3 color = background(frame, ray.Direction);
  float  tHit  = ray.TMax;
  if(query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
  {
    // the part table is laid out BLAS by BLAS: the instance's custom index is its BLAS's first entry
    const GpuPart part     = frame.parts[query.CommittedInstanceID() + query.CommittedGeometryIndex()];
    const uint    first    = query.CommittedPrimitiveIndex() * 3;
    const uint3   triangle = uint3(part.indices[first], part.indices[first + 1], part.indices[first + 2]);
    const float2  b        = query.CommittedTriangleBarycentrics();
    float3        normal;
    if(part.normals != nullptr)
      normal = vertex3(part.normals, triangle.x) * (1.0 - b.x - b.y) + vertex3(part.normals, triangle.y) * b.x
               + vertex3(part.normals, triangle.z) * b.y;
    else  // the file gave none: the face's own, as glTF has it
    {
      const float3 p0 = vertex3(part.positions, triangle.x);
      normal          = cross(vertex3(part.positions, triangle.y) - p0, vertex3(part.positions, triangle.z) - p0);
    }

    // a normal goes to the world by the inverse transpose: row vector times world-to-object's 3x3
    const float3x4 worldToObject = query.CommittedWorldToObject3x4();
    const float3x3 inverseLinear = float3x3(worldToObject[0].xyz, worldToObject[1].xyz, worldToObject[2].xyz);
    float3         n             = normalize(mul(normal, inverseLinear));
    if(dot(n, ray.Direction) > 0.0)
      n = -n;  // seen from behind: light the side facing the eye

    color = shade(frame, frame.materials[part.material].baseColor.rgb, n);
    tHit  = query.CommittedRayT();
  }

  // the ground in front of what was hit, as much of it as its fade leaves: the path tracer meets it
  // with that probability, so this is what it converges to
  const float tGround = groundCrossing(frame, ray, tHit);
  if(tGround >= 0.0)
  {
    const float3 at = ray.Origin + ray.Direction * tGround;
    color           = lerp(color, shade(frame, frame.groundColor.rgb, float3(0.0, 1.0, 0.0)), groundShare(frame, at));
  }

  // the image holds the picture's encoded colour, which the blit copies to the (UNORM) swapchain
  color *= frame.exposure;
  if(frame.toneMap == kToneMapAces)
    color = tonemapAces(color);
  else
    color = tonemapNeutral(color);
  color           = toSrgb(color);
  g_output[id.xy] = float4(frameGuide(frame, color, id.xy), 1.0);
}
