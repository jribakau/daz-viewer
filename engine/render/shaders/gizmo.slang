// The gizmo's lines over the picture (gizmo.h): each group reads the lines once into its shared memory,
// then each of its pixels takes the colour of the line that covers it most (gizmoCover), over what the
// picture shows there. Dispatched over the lines' bounds only.

#include "gizmo.h"
#include "shader_io.h"

[[vk::binding(0, 0)]] [format("rgba16f")] RWTexture2D<float4> g_picture;  // sRGB-encoded (develop.slang)
[[vk::push_constant]] ConstantBuffer<GizmoPush>               g_push;

groupshared GizmoLineGpu s_lines[kGizmoMostLines];

[shader("compute")]
[numthreads(kGizmoGroupSide, kGizmoGroupSide, 1)]
void main(uint3 id: SV_DispatchThreadID, uint index: SV_GroupIndex)
{
  const GizmoPush push  = g_push;
  const uint      count = min(push.count, kGizmoMostLines);
  for(uint i = index; i < count; i += uint(kGizmoGroupSide * kGizmoGroupSide))
    s_lines[i] = push.lines[i];
  GroupMemoryBarrierWithGroupSync();

  const uint2 pixel = push.origin + id.xy;
  if(any(pixel >= push.size))
    return;
  const float2 at    = float2(pixel) + 0.5;
  float        best  = 0.0;
  float3       color = float3(0.0);
  for(uint i = 0; i < count; ++i)
  {
    const GizmoLineGpu drawn = s_lines[i];
    const float        cover = gizmoCover(at, drawn.from, drawn.to, drawn.halfWidth) * drawn.color.a;
    // the later of two lines as strong: what is drawn last lies on top (a lit handle, the turn's arc)
    if(cover > 0.0 && cover >= best)
    {
      best  = cover;
      color = drawn.color.rgb;
    }
  }
  if(best > 0.0)
  {
    const float4 shown = g_picture[pixel];
    g_picture[pixel]   = float4(lerp(shown.rgb, color, best), shown.a);
  }
}
