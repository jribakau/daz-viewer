// Local exposure's grid (local_exposure.h, render/local_exposure_pass.*) of the frame's light, bloom's
// glow in it, for the develop pass to read each pixel's region from (develop.slang).
//   localExposureSplat: one workgroup a cell: its 2x2 blocks' stops from mid grey summed into the
//                       cell's bins in groupshared integers (fixed point), written as (stops summed,
//                       blocks)
//   localExposureBlur:  the grid blurred 1 2 1 across the cells and the bins, a thread a cell's bin

#include "develop_light.h.slang"
#include "display.h.slang"  // kLuminance
#include "local_exposure.h"
#include "shader_io.h"

[[vk::binding(0, 0)]] Sampler2D<float4>                 g_light;     // the accumulation's, linear, clamped to the edge
[[vk::binding(1, 0)]] Sampler2D<float4>                 g_denoised;  // Ray Reconstruction's
[[vk::binding(2, 0)]] Sampler2D<float4>                 g_glow;      // bloom's (develop_light.h.slang)
[[vk::binding(3, 0)]] Sampler2D<float4>                 g_star;
[[vk::push_constant]] ConstantBuffer<LocalExposurePush> g_push;

// The light at `uv`, as the develop pass takes it: the accumulation's and Ray Reconstruction's blended,
// and bloom's glow in it
float3 lightAt(float2 uv)
{
  const float share = g_push.lightShare;
  float3      light = share >= 1.0 ? g_light.SampleLevel(uv, 0).rgb :
                      share <= 0.0 ? g_denoised.SampleLevel(uv, 0).rgb :
                                     lerp(g_denoised.SampleLevel(uv, 0).rgb, g_light.SampleLevel(uv, 0).rgb, share);
  if(g_push.bloom > 0.0)
    light = withGlow(light, glowAt(g_glow, g_star, uv, g_push.size, g_push.bloomStar), g_push.bloom, g_push.exposure);
  return light;
}

groupshared int  g_sum[kLocalExposureBins];    // a bin's stops, fixed point (localExposureFixed)
groupshared uint g_count[kLocalExposureBins];  // its blocks

[shader("compute")]
[numthreads(kLocalExposureGroup, kLocalExposureGroup, 1)]
void localExposureSplat(uint3 group: SV_GroupID, uint3 local: SV_GroupThreadID, uint index: SV_GroupIndex)
{
  if(index < kLocalExposureBins)
  {
    g_sum[index]   = 0;
    g_count[index] = 0;
  }
  GroupMemoryBarrierWithGroupSync();

  // The cell's pixels two by two: each 2x2 block's mean in one bilinear tap at its middle (the sampler
  // clamps at the picture's edge), a quarter of the reads and the sums. The develop pass reads each
  // pixel's own luminance, so an edge stays sharp.
  const int2 size   = int2(g_push.size);
  const int  cell   = localExposureCellSize(size.y);
  const int  blocks = cell / 2;  // a side's, the cell's side being even
  const int2 origin = int2(group.xy) * blocks;
  for(int y = int(local.y); y < blocks; y += kLocalExposureGroup)
  {
    for(int x = int(local.x); x < blocks; x += kLocalExposureGroup)
    {
      const int2 block = origin + int2(x, y);
      if(any(block * 2 >= size))
        continue;
      const float l = dot(lightAt((float2(block) * 2.0 + 1.0) / float2(size)), kLuminance);
      if(!isfinite(l))  // a sun's disk past half floats, or a NaN: no region's level
        continue;
      const float s = localExposureStops(l, g_push.exposure);
      const int   b = localExposureBin(s);
      InterlockedAdd(g_sum[b], localExposureFixed(s));
      InterlockedAdd(g_count[b], 1u);
    }
  }
  GroupMemoryBarrierWithGroupSync();

  if(index < kLocalExposureBins)
    g_push.grid[localExposureIndex(int(group.x), int(group.y), int(index), localExposureCells(size.x, cell))] =
        float2(float(g_sum[index]) / kLocalExposureFixed, float(g_count[index]));
}

[shader("compute")]
[numthreads(kLocalExposureBlurGroup, 1, 1)]
void localExposureBlur(uint3 id: SV_DispatchThreadID)
{
  const int2 size  = int2(g_push.size);
  const int  cell  = localExposureCellSize(size.y);
  const int2 cells = int2(localExposureCells(size.x, cell), localExposureCells(size.y, cell));
  const int  i     = int(id.x);
  if(i >= cells.x * cells.y * kLocalExposureBins)
    return;
  const int bin = i % kLocalExposureBins;
  const int at  = i / kLocalExposureBins;
  const int cx  = at % cells.x;
  const int cy  = at / cells.x;
  float2    sum = float2(0.0);
  for(int dy = -1; dy <= 1; dy++)
    for(int dx = -1; dx <= 1; dx++)
      for(int dz = -1; dz <= 1; dz++)
      {
        const int x = clamp(cx + dx, 0, cells.x - 1);
        const int y = clamp(cy + dy, 0, cells.y - 1);
        const int z = clamp(bin + dz, 0, kLocalExposureBins - 1);
        sum += localExposureBlurWeight(dx) * localExposureBlurWeight(dy) * localExposureBlurWeight(dz)
               * g_push.grid[localExposureIndex(x, y, z, cells.x)];
      }
  g_push.regions[i] = sum;
}
