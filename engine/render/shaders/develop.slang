// Develops the frame's light into its picture, as the old renderer's output pass does for the tone
// maps drawn so far: the exposure, the look's tone map (display.h.slang), sRGB's encoding, and the
// frame guide over it. The light is the accumulation's, Ray Reconstruction's, or a blend of the two
// while the one hands over to the other. The picture holds the encoded colour, which the blit copies
// to the (UNORM) swapchain.

#include "display.h.slang"
#include "shader_io.h"

[[vk::binding(0, 0)]] [format("rgba32f")] RWTexture2D<float4> g_light;  // scene light, linear
[[vk::binding(1, 0)]] RWTexture2D<float4>                     g_picture;
[[vk::binding(2, 0)]] RWTexture2D<float4>                     g_denoised;  // Ray Reconstruction's light
[[vk::push_constant]] ConstantBuffer<DevelopPush>             g_push;

// The frame guide, as the app draws it over the view (Viewport.svelte's .gate): the view outside the
// frame dimmed to this share, and the frame's outline white at this opacity, a pixel wide
static const float kGuideOutside      = 0.55;
static const float kGuideOutline      = 0.55;
static const float kGuideOutlineWidth = 1.0;  // pixels, as the app's 1px border

// The frame guide over a pixel's encoded colour
float3 frameGuide(DevelopPush develop, float3 color, uint2 pixel)
{
  const float4 rect = develop.frameRect;
  if(rect.z >= 1.0 && rect.w >= 1.0)
    return color;  // no frame
  const float2 lo = rect.xy * float2(develop.size), hi = (rect.xy + rect.zw) * float2(develop.size);
  const float2 p  = float2(pixel) + 0.5;
  if(any(p < lo - kGuideOutlineWidth) || any(p > hi + kGuideOutlineWidth))
    return color * kGuideOutside;
  if(any(p < lo) || any(p > hi))
    return lerp(color * kGuideOutside, float3(1.0), kGuideOutline);  // over the dimming, as CSS paints an outline
  return color;
}

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint3 id: SV_DispatchThreadID)
{
  const DevelopPush develop = g_push;
  if(id.x >= develop.size.x || id.y >= develop.size.y)
    return;

  float3 light = develop.lightShare >= 1.0 ? g_light[id.xy].rgb :
                 develop.lightShare <= 0.0 ? g_denoised[id.xy].rgb :
                                             lerp(g_denoised[id.xy].rgb, g_light[id.xy].rgb, develop.lightShare);
  float3 color = light * develop.exposure;
  if(develop.toneMap == kToneMapAces)
    color = tonemapAces(color);
  else
    color = tonemapNeutral(color);
  color            = toSrgb(color);
  g_picture[id.xy] = float4(frameGuide(develop, color, id.xy), 1.0);
}
