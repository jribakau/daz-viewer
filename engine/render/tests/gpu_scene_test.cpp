#include "engine/render/gpu_scene.hpp"

#include <gtest/gtest.h>
#include <vulkan/vulkan_core.h>

#include <array>
#include <memory>

using fv::render::stopsEveryRay;
using fv::scene::Image;
using fv::scene::Material;
using fv::scene::RenderScene;

namespace {
// A scene of one image in `format`, its alpha taken from `alphaFrom` (Image::swizzle)
RenderScene withImage(VkFormat format, uint8_t alphaFrom) {
  RenderScene scene;
  scene.images = {std::make_shared<const Image>(
      Image{.format = uint32_t(format), .width = 4, .height = 4, .swizzle = {0, 1, 2, alphaFrom}, .levels = {{}}})};
  return scene;
}

Material textured(Material::Alpha alpha) {
  Material material{.alpha = alpha};
  material.baseColorTexture.image = 0u;
  return material;
}

constexpr std::array<int32_t, 1> kRead    = {0};
constexpr std::array<int32_t, 1> kLeftOut = {-1};
constexpr uint8_t                kAlpha   = 3;
}  // namespace

TEST(GpuScene, AnOpaqueMaterialOrOneWholeEverywhereStopsEveryRay) {
  const RenderScene none;
  EXPECT_TRUE(stopsEveryRay(Material{}, none, {}));
  EXPECT_TRUE(stopsEveryRay(Material{.alpha = Material::Alpha::Blend}, none, {}));  // alpha 1, no texture
  EXPECT_FALSE(stopsEveryRay(Material{.alpha = Material::Alpha::Blend, .baseColor = {1, 1, 1, 0.8f}}, none, {}));
  EXPECT_TRUE(stopsEveryRay(Material{.alpha = Material::Alpha::Mask, .alphaCutoff = 0.5f, .baseColor = {1, 1, 1, 0.6f}}, none, {}));
  EXPECT_FALSE(stopsEveryRay(Material{.alpha = Material::Alpha::Mask, .alphaCutoff = 0.5f, .baseColor = {1, 1, 1, 0.4f}}, none, {}));
}

TEST(GpuScene, ATextureWithAlphaLetsRaysThroughAndOneWithoutDoesnt) {
  const Material blend = textured(Material::Alpha::Blend);
  EXPECT_FALSE(stopsEveryRay(blend, withImage(VK_FORMAT_BC7_SRGB_BLOCK, kAlpha), kRead));
  EXPECT_TRUE(stopsEveryRay(blend, withImage(VK_FORMAT_BC1_RGB_SRGB_BLOCK, kAlpha), kRead));  // no alpha: 1
  EXPECT_TRUE(stopsEveryRay(blend, withImage(VK_FORMAT_BC7_SRGB_BLOCK, Image::kOne), kRead));
  EXPECT_TRUE(stopsEveryRay(blend, withImage(VK_FORMAT_BC7_SRGB_BLOCK, kAlpha), kLeftOut));  // read as white
}

TEST(GpuScene, AlphaTakenFromAColourChannelOrZeroLetsRaysThrough) {
  const Material blend = textured(Material::Alpha::Blend);
  EXPECT_FALSE(stopsEveryRay(blend, withImage(VK_FORMAT_BC4_UNORM_BLOCK, 0), kRead));  // a grey cut-out, "rrrr"
  EXPECT_FALSE(stopsEveryRay(blend, withImage(VK_FORMAT_BC7_SRGB_BLOCK, Image::kZero), kRead));
}
