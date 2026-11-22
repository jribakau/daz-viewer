// HDR display output (render::HdrPass; the old renderer's hdr_output.h.slang): the picture an HDR display
// is shown. Every look ends in an SDR tone map, which squeezes the scene's highlights under SDR white; on
// an HDR display each pixel of the SDR picture, graded as it is, is shown brighter by a gain: the tone
// map's value with the display's headroom over its SDR value. Below a knee the gain is 1, so the look is
// unchanged where the SDR curve doesn't compress.
//   - Khronos PBR Neutral has a peak of its own to move: hdrNeutral() is it compressing to the display's
//     peak instead of SDR white (at a peak of 1 the same curve).
//   - ACES has none: its shoulder is opened again (hdrOpenShoulder), so what the SDR curve brought close
//     to white rises toward the peak instead, reaching it where the SDR curve reaches white: the one
//     rational curve that meets the SDR value at the knee with the same slope and ends at the peak.
// Values are linear and relative to SDR white (1 is the SDR picture's white, which the display shows at
// its SDR white level); `peak` is the display's peak in those units, at least 1. Then the signal: scRGB
// (linear BT.709, 1 at 80 nits) or HDR10 (BT.2020 through SMPTE ST 2084's PQ curve). Read by the shaders
// and by C++ (render/tests).
#ifndef FV_HDR_OUTPUT_H
#define FV_HDR_OUTPUT_H

#ifdef __cplusplus
#include "engine/render/shaders/cpp_hlsl.h"
namespace fv::render::shaderio {
#endif

/// Khronos PBR Neutral's constants (the specification's, github.com/KhronosGroup/ToneMapping, PBR_Neutral),
/// for SDR (display.h.slang's tonemapNeutral) and HDR alike: the reflection a shiny dielectric adds over its
/// base colour facing the eye, which the curve takes off again so a base colour comes out as it is; the
/// brightest channel past which highlights are compressed, 0.8 in before that is taken off; and how fast a
/// compressed colour goes white (nvpro_core2's highlightDesaturation makes it a handle, which isn't read here)
static const float kNeutralReflection   = 0.04F;
static const float kNeutralCompressFrom = 0.8F - kNeutralReflection;
static const float kNeutralDesaturation = 0.15F;
/// Where ACES's SDR result starts to be opened: half of SDR white, as it compresses all the way up
static const float kHdrAcesKnee = 0.5F;

/// An SDR value `s` (linear, at most 1) opened above `knee` toward `peak`: s itself up to the knee, then
/// rising with the same slope there and reaching `peak` where s reaches 1
inline float hdrOpenShoulder(float s, float knee, float peak) {
  if(s <= knee || knee >= 1.0F || peak <= 1.0F)
    return s;
  const float d = 1.0F - knee;          // the SDR shoulder's height
  const float D = peak - knee;          // the HDR one's
  const float w = 1.0F - min(s, 1.0F);  // how far below SDR white
  return peak - D * D * w / (d * d + (D - d) * w);
}

/// Khronos PBR Neutral compressing toward `peak` instead of SDR white, as its reference gives it at a peak
/// of 1 (pbrNeutral.glsl; display.h.slang's tonemapNeutral is this at 1): a colour whose brightest channel
/// is under kNeutralCompressFrom comes out as it went in, less the reflection (less of it under twice the
/// reflection, so black stays black); a brighter one has that channel brought under `peak` with its hue
/// kept, then eased to white the more it was compressed
inline float3 hdrNeutral(float3 color, float peak) {
  color              = max(color, float3(0.0F, 0.0F, 0.0F));
  const float lowest = min(color.x, min(color.y, color.z));
  const float offset = lowest < 2.0F * kNeutralReflection ? lowest - lowest * lowest / (4.0F * kNeutralReflection) : kNeutralReflection;
  color           = color - float3(offset, offset, offset);
  const float top = max(color.x, max(color.y, color.z));
  if(top < kNeutralCompressFrom)
    return color;
  const float d       = peak - kNeutralCompressFrom;
  const float newPeak = peak - d * d / (top + d - kNeutralCompressFrom);
  color               = color * (newPeak / top);
  const float toWhite = 1.0F - 1.0F / (kNeutralDesaturation * (top - newPeak) + 1.0F);
  return lerp(color, float3(newPeak, newPeak, newPeak), toWhite);
}

/// The gain on a pixel of the SDR picture for the HDR display, by brightest channels: the tone map's
/// value with the display's headroom over its SDR value. `aces` says which tone map (else Neutral),
/// `curveInput` is the colour it takes (exposed and white balanced) and `sdrCurve` its SDR result for it,
/// linear and before the grade. 1 where the SDR curve doesn't compress, so the SDR look stays there; hue
/// and saturation stay everywhere.
inline float hdrGain(bool aces, float3 curveInput, float3 sdrCurve, float peak) {
  const float sdr = max(sdrCurve.x, max(sdrCurve.y, sdrCurve.z));
  if(!(sdr > 0.0F) || peak <= 1.0F)
    return 1.0F;
  float hdr = 0.0F;
  if(aces)
    hdr = hdrOpenShoulder(sdr, kHdrAcesKnee, peak);
  else {
    const float3 c = hdrNeutral(curveInput, peak);
    hdr            = max(c.x, max(c.y, c.z));
  }
  return max(hdr / sdr, 1.0F);
}

// --- the signal

/// scRGB's 1, nits
static const float kScRgbNits = 80.0F;
/// PQ's 1, nits: SMPTE ST 2084's peak
static const float kPqPeakNits = 10000.0F;
/// SMPTE ST 2084's constants
static const float kPqM1 = 2610.0F / 16384.0F;
static const float kPqM2 = 2523.0F / 4096.0F * 128.0F;
static const float kPqC1 = 3424.0F / 4096.0F;
static const float kPqC2 = 2413.0F / 4096.0F * 32.0F;
static const float kPqC3 = 2392.0F / 4096.0F * 32.0F;

/// SMPTE ST 2084's inverse EOTF: light `nits` as PQ's signal, 0 to 1
inline float pqEncode(float nits) {
  const float y  = min(max(nits / kPqPeakNits, 0.0F), 1.0F);
  const float ym = pow(y, kPqM1);
  return pow((kPqC1 + kPqC2 * ym) / (1.0F + kPqC3 * ym), kPqM2);
}

/// Linear BT.709 light to BT.2020's primaries (ITU-R BT.2087), a row at a time
inline float3 bt709ToBt2020(float3 c) {
  return float3(0.6274039F * c.x + 0.3292830F * c.y + 0.0433131F * c.z, 0.0690973F * c.x + 0.9195404F * c.y + 0.0113623F * c.z,
                0.0163914F * c.x + 0.0880133F * c.y + 0.8955953F * c.z);
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
