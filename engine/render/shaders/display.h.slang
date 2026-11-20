// The display transform: scene light to the picture's sRGB-encoded colour, as the old renderer's
// output pass gives it for the tone maps drawn so far: Khronos PBR Neutral, and ACES (nvpro_core2's
// tonemapKhronosPBR and tonemapACES, then saturate). Each curve here gives display-linear colour, and
// toSrgb encodes it.

#ifndef FV_DISPLAY_H
#define FV_DISPLAY_H

// Khronos PBR Neutral's constants (the specification's, github.com/KhronosGroup/ToneMapping,
// PBR_Neutral): the reflection a shiny dielectric adds over its base colour facing the eye, which the
// curve takes off again so a base colour comes out as it is; the brightest channel past which
// highlights are compressed, 0.8 in before that is taken off; and how fast a compressed colour goes
// white (nvpro_core2's highlightDesaturation makes it a handle, which isn't read here yet).
static const float kNeutralReflection   = 0.04;
static const float kNeutralCompressFrom = 0.8 - kNeutralReflection;
static const float kNeutralDesaturation = 0.15;

// The Khronos PBR Neutral tone mapper, as its reference gives it (pbrNeutral.glsl), to display-linear
// colour in 0 to 1: a colour whose brightest channel is under kNeutralCompressFrom comes out as it
// went in, less the reflection (less of it under twice the reflection, so black stays black); a
// brighter one has that channel brought under 1 with its hue kept, then eased to white the more it
// was compressed.
float3 tonemapNeutral(float3 color)
{
  color              = max(color, 0.0);  // the curve is for light, which is never less
  const float lowest = min(color.r, min(color.g, color.b));
  const float offset = lowest < 2.0 * kNeutralReflection ? lowest - lowest * lowest / (4.0 * kNeutralReflection) : kNeutralReflection;
  color -= offset;

  const float peak = max(color.r, max(color.g, color.b));
  if(peak < kNeutralCompressFrom)
    return color;
  const float headroom = 1.0 - kNeutralCompressFrom;
  const float newPeak  = 1.0 - headroom * headroom / (peak + headroom - kNeutralCompressFrom);
  color *= newPeak / peak;
  const float toWhite = 1.0 - 1.0 / (kNeutralDesaturation * (peak - newPeak) + 1.0);
  return lerp(color, float3(newPeak), toWhite);
}

// Stephen Hill's fit of ACES's reference rendering and output transforms (MJP's BakingLab, via
// Narkowicz), to display-linear colour. Clamped after the output matrix, as BakingLab's is: a
// saturated colour can come out of it below 0, which pow would make a NaN.
float3 tonemapAces(float3 color)
{
  const float3x3 inputMat = float3x3(0.59719, 0.07600, 0.02840,  //
                                     0.35458, 0.90834, 0.13383,  //
                                     0.04823, 0.01566, 0.83777);
  color                   = mul(color, inputMat);
  const float3 a          = color * (color + 0.0245786) - 0.000090537;
  const float3 b          = color * (0.983729 * color + 0.4329510) + 0.238081;
  color                   = a / b;  // b's constant term keeps it from 0
  const float3x3 outputMat = float3x3(1.60475, -0.10208, -0.00327,  //
                                      -0.53108, 1.10813, -0.07276,  //
                                      -0.07367, -0.00605, 1.07602);
  return saturate(mul(color, outputMat));
}

// Linear to sRGB's encoding (IEC 61966-2-1)
float3 toSrgb(float3 linear)
{
  const float3 low  = linear * 12.92;
  const float3 high = 1.055 * pow(max(linear, 0.0), 1.0 / 2.4) - 0.055;
  return select(linear > 0.0031308, high, low);
}

#endif
