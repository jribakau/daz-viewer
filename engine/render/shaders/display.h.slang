// The display transform: scene light to the picture's sRGB-encoded colour, as the old renderer's
// output pass gives it for the ACES tone map (nvpro_core2's tonemapACES, then saturate).

#ifndef FV_DISPLAY_H
#define FV_DISPLAY_H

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
