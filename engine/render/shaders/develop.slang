// Develops the frame's light into its picture, as the old renderer's output pass does for the tone
// maps drawn so far: the exposure, the look's tone map (display.h.slang), sRGB's encoding, and the
// frame guide over it. The light is the accumulation's, Ray Reconstruction's, or a blend of the two
// while the one hands over to the other. The picture holds the encoded colour, dithered across the
// 8 bits it is shown in, which the blit copies to the (UNORM) swapchain.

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

// The levels the picture is shown in, less one: the swapchain's 8 bits
static const float kOutputLevelsMinus1 = 255.0;
// R2's steps across the image (Roberts 2018), the dither's noise a pixel: the old renderer's, after
// Fardan Niqbal's survey of dither noise (shadertoy.com/view/cl2GRm)
static const float2 kR2Steps = float2(0.245122331, 0.430159704);

// A pixel's encoded colour dithered across a level of the output (the old renderer's tonemap dither):
// without it a slow gradient, the blurred backdrop or the floor's fade, bands. Triangular noise over
// two levels, so the noise looks the same at every brightness, and uniform over one at the ends,
// where the triangle's would be clipped.
float3 dither(float3 color, uint2 pixel)
{
  float noise          = frac(dot(float2(pixel), kR2Steps));  // 0..1
  noise                = 0.5 - 2.0 * abs(noise - 0.5);        // a triangle wave of it, -0.5..0.5
  const float triangle = sign(noise) * (1.0 - sqrt(1.0 - 2.0 * abs(noise)));  // -1..1, triangular
  const float  half    = 0.5 / kOutputLevelsMinus1;
  const float3 atEnds  = float3(color < half) + float3(color > 1.0 - half);
  return color + lerp(float3(triangle), float3(noise), atEnds) / kOutputLevelsMinus1;
}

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
  g_picture[id.xy] = float4(dither(frameGuide(develop, color, id.xy), id.xy), 1.0);
}
