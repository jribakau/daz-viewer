#include "engine/render/shaders/surface_read.h"

#include <gtest/gtest.h>

using namespace fv::render::shaderio;

namespace {
// Every texture white: what a material without textures reads
SurfaceTexels white() {
  const float4 one(1.0f);
  return {one, one, one, one, one, one, one};
}

GpuMaterial plain() {
  GpuMaterial m{};
  m.baseColor          = float4(0.8f, 0.6f, 0.4f, 0.5f);
  m.metallic           = 0.25f;
  m.roughness          = 0.5f;
  m.ior                = 1.4f;
  m.specularColor      = float4(1.0f, 0.9f, 0.8f, 0.7f);
  m.specular2          = 0.3f;
  m.specular2Roughness = 0.2f;
  m.alpha              = kAlphaOpaque;
  return m;
}
}  // namespace

TEST(SurfaceRead, EachFactorIsTimesItsTexturesChannel) {
  SurfaceTexels texels      = white();
  texels.baseColor          = float4(0.5f, 1.0f, 0.25f, 1.0f);
  texels.metallicRoughness  = float4(0.0f, 0.5f, 0.5f, 1.0f);  // roughness in green, metallic in blue
  texels.specular           = float4(0.0f, 0.0f, 0.0f, 0.5f);  // its factor in alpha
  texels.specular2          = float4(0.5f, 0.0f, 0.0f, 1.0f);  // in red
  texels.specular2Roughness = float4(0.0f, 0.5f, 0.0f, 1.0f);  // in green
  const GpuSurface s        = readSurface(plain(), texels, true);
  EXPECT_FLOAT_EQ(s.baseColor.x, 0.4f);
  EXPECT_FLOAT_EQ(s.baseColor.y, 0.6f);
  EXPECT_FLOAT_EQ(s.baseColor.z, 0.1f);
  EXPECT_FLOAT_EQ(s.baseColor.w, 1.0f);  // opaque: its alpha isn't read
  EXPECT_FLOAT_EQ(s.factors.x, 0.125f);  // metallic
  EXPECT_FLOAT_EQ(s.factors.y, 0.25f);   // roughness
  EXPECT_FLOAT_EQ(s.factors.z, 0.15f);   // the second specular's weight
  EXPECT_FLOAT_EQ(s.factors.w, 0.1f);    // and its roughness
  EXPECT_FLOAT_EQ(s.specularColor.w, 0.35f);
  EXPECT_FLOAT_EQ(s.emission.w, 1.4f);  // the IOR
  EXPECT_EQ(glm::vec3(s.emission), glm::vec3(0.0f));
}

TEST(SurfaceRead, AMaskIsCutOffAndABlendKeepsItsAlpha) {
  GpuMaterial   mask   = plain();
  SurfaceTexels texels = white();
  mask.alpha           = kAlphaMask;
  mask.alphaCutoff     = 0.4f;
  EXPECT_FLOAT_EQ(readSurface(mask, texels, true).baseColor.w, 1.0f);  // 0.5 over its cut-off
  mask.alphaCutoff = 0.6f;
  EXPECT_FLOAT_EQ(readSurface(mask, texels, true).baseColor.w, 0.0f);
  GpuMaterial blend = plain();
  blend.alpha       = kAlphaBlend;
  texels.baseColor  = float4(1.0f, 1.0f, 1.0f, 0.5f);
  EXPECT_FLOAT_EQ(readSurface(blend, texels, true).baseColor.w, 0.25f);
}

TEST(SurfaceRead, AnEmitterGivesOffItsTexturedLightFromItsFrontAloneWhenItSaysSo) {
  GpuMaterial   lamp   = plain();
  SurfaceTexels texels = white();
  lamp.emissive        = float4(4.0f, 2.0f, 1.0f, 1.0f);  // off its front alone
  texels.emissive      = float4(0.5f, 0.5f, 0.5f, 1.0f);
  EXPECT_EQ(glm::vec3(readSurface(lamp, texels, true).emission), glm::vec3(2.0f, 1.0f, 0.5f));
  EXPECT_EQ(glm::vec3(readSurface(lamp, texels, false).emission), glm::vec3(0.0f));
  lamp.emissive.w = 0.0f;  // both sides
  EXPECT_EQ(glm::vec3(readSurface(lamp, texels, false).emission), glm::vec3(2.0f, 1.0f, 0.5f));
}
