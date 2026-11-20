// The still's Keep detail per pixel (still_keep.h, the old renderer's still_keep.slang): over the
// denoised image, each pixel whose samples have converged takes back its own light. The noise is
// averaged over the pixel and its eight neighbours, so the share kept changes smoothly and a lone pixel
// doesn't flip between the two images. Each pixel writes only itself and reads only its own denoised
// value, so the output is the denoised image.

#include "shader_io.h"
#include "still_keep.h"
#include "nvshaders/functions.h.slang"  // luminance

[[vk::binding(0, 0)]] [format("rgba32f")] RWTexture2D<float4> g_denoised;
[[vk::binding(1, 0)]] [format("rgba32f")] RWTexture2D<float4> g_light;    // the still's, the samples' mean
[[vk::binding(2, 0)]] [format("r32f")] RWTexture2D<float>     g_moments;  // the mean of their luminance squared
[[vk::push_constant]] ConstantBuffer<StillKeepPush>           g_push;

// The neighbourhood a pixel's noise is averaged over: its own and the eight about it
static const int kNeighbourhood = 1;

float noiseAt(int2 pixel)
{
  return stillKeepNoise(g_moments[pixel], luminance(g_light[pixel].rgb), int(g_push.samples));
}

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint3 id: SV_DispatchThreadID)
{
  const int2 size  = int2(g_push.size);
  const int2 pixel = int2(id.xy);
  if(any(pixel >= size))
    return;

  // the mean of the neighbourhood's noise squared; with too few samples anywhere in it, none kept
  float sum    = 0.0;
  bool  tooFew = false;
  for(int dy = -kNeighbourhood; dy <= kNeighbourhood; dy++)
    for(int dx = -kNeighbourhood; dx <= kNeighbourhood; dx++)
    {
      const float n = noiseAt(clamp(pixel + int2(dx, dy), int2(0), size - 1));
      tooFew        = tooFew || n < 0.0;
      sum += n;
    }
  const float count = float((2 * kNeighbourhood + 1) * (2 * kNeighbourhood + 1));
  const float share = stillKeepShare(tooFew ? -1.0 : sum / count, g_push.threshold);
  if(share <= 0.0)
    return;
  // a weighted sum, not a lerp: an infinite light (a sun's disk) would make that NaN
  g_denoised[pixel] = g_denoised[pixel] * (1.0 - share) + g_light[pixel] * share;
}
