// HDR display output (render::HdrPass, hdr_output.h): the picture as the HDR display is sent it. The
// develop pass wrote it for the display beside the SDR picture (linear, relative to SDR white); what the
// overlays drew over the SDR picture since (the selection's outline, the grid, the gizmo) differs from
// the copy kept before them, and takes its SDR colour at SDR white. Then the signal: scRGB, or HDR10's
// BT.2020 through the PQ curve. The old renderer's composeHdr, with the signal's encoding.

#include "display.h.slang"
#include "hdr_output.h"
#include "shader_io.h"

[[vk::binding(0, 0)]] RWTexture2D<float4>                     g_picture;  // the SDR picture, overlays and all, sRGB-encoded
[[vk::binding(1, 0)]] [format("rgba16f")] RWTexture2D<float4> g_kept;     // and as it was before them
[[vk::binding(2, 0)]] [format("rgba16f")] RWTexture2D<float4> g_hdr;      // the HDR picture in, the signal out
[[vk::push_constant]] ConstantBuffer<HdrComposePush>          g_push;

// The largest half float: the image is RGBA16F
static const float kHalfMax = 65504.0;

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint3 id: SV_DispatchThreadID)
{
  const HdrComposePush push = g_push;
  if(id.x >= push.size.x || id.y >= push.size.y)
    return;

  const float4 sdr    = g_picture[id.xy];
  const float3 linear = any(sdr != g_kept[id.xy]) ? fromSrgb(saturate(sdr.rgb)) : g_hdr[id.xy].rgb;
  float3       signal = linear * push.paperWhite;
  if(push.signal == kHdrPq)
  {
    const float3 wide = max(bt709ToBt2020(signal), 0.0);  // nits, BT.2020's primaries
    signal            = float3(pqEncode(wide.r), pqEncode(wide.g), pqEncode(wide.b));
  }
  g_hdr[id.xy] = float4(min(signal, float3(kHalfMax)), 1.0);
}
