// The frame's light with bloom's glow in it, as the develop pass's stages after bloom take it
// (develop.slang, local_exposure.slang): the glow, the pyramid bloom.slang summed up, and its star,
// read at a place of the picture and added to the light there.

#ifndef FV_DEVELOP_LIGHT_H
#define FV_DEVELOP_LIGHT_H

#include "bloom.h"

// Bloom's glow at `uv` of a picture `size` big: its first level's (half the picture's) through the
// tent, and `star` of it the star's, in the units of the tone map's white
float3 glowAt(Sampler2D<float4> glow, Sampler2D<float4> starImage, float2 uv, uint2 size, float star)
{
  const float2 texel = 1.0 / float2(float(bloomLevelSide(int(size.x), 1)), float(bloomLevelSide(int(size.y), 1)));
  float3       sum   = float3(0.0);
  for(int i = 0; i < kBloomTentTaps; i++)
    sum += bloomTentWeight(i) * glow.SampleLevel(uv + bloomTentOffset(i) * texel, 0).rgb;
  if(star > 0.0)
    sum = sum * (1.0 - star) + starImage.SampleLevel(uv, 0).rgb * star;
  return sum;
}

// `light` with `bloom` of it moved into the glow, which is in the units of the tone map's white at
// `exposure`: a weighted sum, so an infinite pixel (a sun's disk) stays that pixel's
float3 withGlow(float3 light, float3 glow, float bloom, float exposure)
{
  return light * (1.0 - bloom) + glow * (bloom / exposure);
}

#endif
