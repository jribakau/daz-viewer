// Bloom's pyramid (bloom.h, render/bloom_pass.*): the glow round bright light and its star, made of
// the frame's light for the develop pass to move a share of it into (develop_light.h.slang).
//   bloomDown: a level from the finer one, Jimenez's 13 taps; from the light itself, each tap in the
//              tone map's white (scale), held under the limit, and the accumulation's and Ray
//              Reconstruction's blended as the develop pass blends them
//   bloomUp:   a level's glow: the level, and the coarser level's glow through the tent, mixed by the
//              tail: the levels summed with geometric weights from the coarsest up
//   bloomStar: the star on its level: taps along each line across the aperture's edges, both ways,
//              normalised (bloomStarNorm)

#include "bloom.h"
#include "shader_io.h"

[[vk::binding(0, 0)]] Sampler2D<float4>                       g_a;  // linear, clamped to the edge
[[vk::binding(1, 0)]] Sampler2D<float4>                       g_b;
[[vk::binding(2, 0)]] [format("rgba16f")] RWTexture2D<float4> g_out;
[[vk::push_constant]] ConstantBuffer<BloomPush>               g_push;

// The largest half float: the levels are RGBA16F
static const float kHalfMax = 65504.0;

// A tap of the source in the pyramid's units: from the light, the accumulation's and Ray
// Reconstruction's blended, scaled, and its brightest channel held under the limit; nothing that isn't
// a finite colour of light
float3 tap(float2 uv)
{
  const float share = g_push.lightShare;
  float3      c     = share >= 1.0 ? g_a.SampleLevel(uv, 0).rgb :
                      share <= 0.0 ? g_b.SampleLevel(uv, 0).rgb :
                                     lerp(g_b.SampleLevel(uv, 0).rgb, g_a.SampleLevel(uv, 0).rgb, share);
  c *= g_push.scale;
  if(!all(isfinite(c)))
    return float3(0.0);
  c             = max(c, float3(0.0));
  const float m = max(c.r, max(c.g, c.b));
  if(g_push.limit > 0.0 && m > g_push.limit)
    c *= g_push.limit / m;
  return c;
}

// The written pixel's centre, in the uv every source shares
float2 centre(uint2 pixel)
{
  return (float2(pixel) + 0.5) / float2(g_push.size);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void bloomDown(uint3 id: SV_DispatchThreadID)
{
  if(any(id.xy >= g_push.size))
    return;
  const float2 uv  = centre(id.xy);
  float3       sum = float3(0.0);
  for(int i = 0; i < kBloomDownTaps; i++)
    sum += bloomDownWeight(i) * tap(uv + bloomDownOffset(i) * g_push.aTexel);
  g_out[id.xy] = float4(min(sum, float3(kHalfMax)), 1.0);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void bloomUp(uint3 id: SV_DispatchThreadID)
{
  if(any(id.xy >= g_push.size))
    return;
  const float2 uv     = centre(id.xy);
  float3       coarse = float3(0.0);
  for(int i = 0; i < kBloomTentTaps; i++)
    coarse += bloomTentWeight(i) * g_b.SampleLevel(uv + bloomTentOffset(i) * g_push.bTexel, 0).rgb;
  const float3 fine = g_a.SampleLevel(uv, 0).rgb;
  g_out[id.xy]      = float4(min(fine * (1.0 - g_push.tail) + coarse * g_push.tail, float3(kHalfMax)), 1.0);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void bloomStar(uint3 id: SV_DispatchThreadID)
{
  if(any(id.xy >= g_push.size))
    return;
  const float2 uv    = centre(id.xy);
  const int    lines = bloomStarLines(g_push.blades);
  float3       sum   = float3(0.0);
  for(int l = 0; l < lines; l++)
  {
    const float a = bloomStarAngle(g_push.blades, g_push.rotation, l);
    // the picture's rows run down: its top is -v
    const float2 step = float2(cos(a), -sin(a)) * g_push.starStep * g_push.aTexel;
    for(int k = 1; k <= kBloomStarTaps; k++)
      sum += bloomStarWeight(k) * (g_a.SampleLevel(uv + step * float(k), 0).rgb + g_a.SampleLevel(uv - step * float(k), 0).rgb);
  }
  sum          = lines > 0 ? sum / bloomStarNorm(lines) : float3(0.0);
  g_out[id.xy] = float4(min(sum, float3(kHalfMax)), 1.0);
}
