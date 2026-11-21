#include "engine/render/gpu_scene.hpp"

#include <gtest/gtest.h>
#include <vulkan/vulkan_core.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <vector>

using fv::render::normalSlopeVariance;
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

namespace {
// An image of one level, `format`, its bytes as given
Image imageOf(VkFormat format, uint32_t width, uint32_t height, std::vector<uint8_t> bytes) {
  std::vector<std::byte> level(bytes.size());
  for(size_t i = 0; i < bytes.size(); ++i)
    level[i] = std::byte(bytes[i]);
  return Image{.format = uint32_t(format), .width = width, .height = height, .levels = {std::move(level)}};
}

// An 8 x 8 RGBA8 normal map: columns tilted alternately by slopes +slope and -slope along x
Image ridges(float slope) {
  const float          length = std::sqrt(1.0f + slope * slope);
  std::vector<uint8_t> bytes;
  for(int y = 0; y < 8; ++y)
    for(int x = 0; x < 8; ++x) {
      const float nx = (x % 2 == 0 ? slope : -slope) / length, nz = 1.0f / length;
      bytes.insert(bytes.end(), {uint8_t(std::lround((nx + 1.0f) * 127.5f)), 128, uint8_t(std::lround((nz + 1.0f) * 127.5f)), 255});
    }
  return imageOf(VK_FORMAT_R8G8B8A8_UNORM, 8, 8, std::move(bytes));
}
}  // namespace

TEST(GpuScene, AFlatNormalMapHasNoReliefAndARidgedOneItsSlopesVariance) {
  EXPECT_NEAR(normalSlopeVariance(ridges(0.0f)), 0.0f, 1e-6f);
  // slopes of +-0.5 along x and none along y: a variance of 0.25 along x, the two axes' mean 0.125
  EXPECT_NEAR(normalSlopeVariance(ridges(0.5f)), 0.125f, 0.005f);
}

TEST(GpuScene, ABc5MapsReliefIsReadFromItsBlocksItsZMadeFromXAndY) {
  // red alternates between its two endpoints, x = +-0.6; green is 0.5 throughout, y = 0: z = 0.8, so
  // slopes of +-0.75 along x, a variance of 0.5625, and its mean with y's none
  std::vector<uint8_t> block   = {204, 51};
  uint64_t             indices = 0;
  for(uint64_t t = 0; t < 16; ++t)
    indices |= (t % 2) << (3 * t);
  for(int i = 0; i < 6; ++i)
    block.push_back(uint8_t(indices >> (8 * i)));
  block.insert(block.end(), {128, 128, 0, 0, 0, 0, 0, 0});
  EXPECT_NEAR(normalSlopeVariance(imageOf(VK_FORMAT_BC5_UNORM_BLOCK, 4, 4, block)), 0.28125f, 0.001f);
}

TEST(GpuScene, AFormatTheMeasureCantReadIsNotKnown) {
  EXPECT_EQ(normalSlopeVariance(imageOf(VK_FORMAT_BC7_UNORM_BLOCK, 4, 4, std::vector<uint8_t>(16))), -1.0f);
  EXPECT_EQ(normalSlopeVariance(Image{}), -1.0f);  // nothing in it
}
