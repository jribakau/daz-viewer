// The water the rain left on a figure's skin at a point of its texture coordinates (the old renderer's
// water.h.slang), looked up in its material's grid (WaterGrid, scene::packWater): the domes in the point's
// cell are spherical caps, round on the skin through each one's toTangent; the highest at the point is the
// water's surface there. weather_trace.h.slang lays it over the surface: the damp as a film, the domes as a
// clear coat.
#ifndef FV_WATER_H_SLANG
#define FV_WATER_H_SLANG

#include "weather_io.h"

/// Domes looked at in a cell, at most (a cell is about a bead across)
static const uint kWaterCellMost = 24;
/// How far past its outline a dome wets the skin, as a share of its radius (scene::kWaterHalo)
static const float kWaterHaloShare = 1.5;
/// The least a dome's length is squared, in the tangent's metres, so a bead's divides by nothing
static const float kWaterLeastLength2 = 1e-20;

/// The coat's tangent-space normal where a dome covers the point (xy; z is what that leaves), how much of
/// the point the water covers (z), and how wet the skin is there (w): the damp all over, and all of it under
/// a dome or its halo. Zero for a dry material.
float4 sampleWater(WaterGrid grid, uint2* cells, uint* refs, WaterItem* items, float2 uv)
{
  float4 out = float4(0.0, 0.0, 0.0, grid.damp);
  if(grid.width == 0 || cells == nullptr)
    return out;
  const int2 cell = int2(floor((uv - grid.uvMin) * grid.cellsPerUv));
  if(any(cell < 0) || cell.x >= int(grid.width) || cell.y >= int(grid.height))
    return out;
  const uint2 run = cells[grid.firstCell + uint(cell.y) * grid.width + uint(cell.x)];
  float       top = 0.0;
  for(uint i = 0; i < min(run.y, kWaterCellMost); i++)
  {
    const WaterItem item = items[refs[run.x + i]];
    // the point and the dome's way from a to b, in metres along the tangent and the bitangent
    const float2x2 toTangent = float2x2(item.toTangent.xy, item.toTangent.zw);
    const float2   p         = mul(toTangent, uv - item.a);
    const float2   s         = mul(toTangent, item.b - item.a);
    const float2   d         = p - s * saturate(dot(p, s) / max(dot(s, s), kWaterLeastLength2));
    const float    r2        = dot(d, d);
    const float    a2        = item.radius * item.radius;
    if(r2 < a2 * kWaterHaloShare * kWaterHaloShare)
      out.w = 1.0;
    if(r2 >= a2)
      continue;
    // a cap of contact radius a and height h is a piece of a sphere of radius (a^2 + h^2) / 2h, whose normal
    // at the point is its offset over that radius
    const float radius = (a2 + item.height * item.height) / (2.0 * item.height);
    const float h      = sqrt(max(radius * radius - r2, 0.0)) - (radius - item.height);
    if(h > top)
    {
      top    = h;
      out.xy = d / radius;
      out.z  = 1.0;
    }
  }
  return out;
}

#endif
