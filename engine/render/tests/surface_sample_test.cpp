#include "engine/render/surface_sample.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>
#include <vulkan/vulkan_core.h>

using fv::render::readTexel;
using fv::render::sampleSurface;
using fv::scene::Material;
using fv::scene::RenderScene;

namespace {
// A 2 x 1 image: black on the left, white on the right, half see-through
std::shared_ptr<const fv::scene::Image> twoTexels(VkFormat format) {
  fv::scene::Image image{.format = uint32_t(format), .width = 2, .height = 1};
  const uint8_t    pixels[] = {0, 0, 0, 255, 255, 255, 255, 128};
  image.levels.emplace_back(reinterpret_cast<const std::byte*>(pixels), reinterpret_cast<const std::byte*>(pixels) + sizeof(pixels));
  return std::make_shared<const fv::scene::Image>(std::move(image));
}

// A unit quad in the XY plane, facing +Z, placed 2 m along X, with one material
RenderScene quad(const Material& material) {
  RenderScene scene;
  scene.vertices   = {{.positions = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}},
                       .normals   = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}},
                       .texCoords = {{0, 0}, {1, 0}, {1, 1}, {0, 1}}}};
  scene.parts      = {{.vertices = 0, .indices = {0, 1, 2, 0, 2, 3}, .material = 0}};
  scene.placements = {{.part = 0, .toWorld = glm::translate(glm::mat4(1.0f), glm::vec3(2, 0, 0))}};
  scene.materials  = {material};
  return scene;
}
}  // namespace

TEST(SurfaceSample, ATexelIsReadBetweenItsNeighboursColourInLinearLight) {
  const auto image = twoTexels(VK_FORMAT_R8G8B8A8_SRGB);
  // at the left texel's centre, the right's, and halfway: sRGB 0.5 decodes to about 0.214
  EXPECT_NEAR(readTexel(*image, {0.25f, 0.5f}, true)->x, 0.0f, 1e-6f);
  EXPECT_NEAR(readTexel(*image, {0.75f, 0.5f}, true)->x, 1.0f, 1e-6f);
  EXPECT_NEAR(readTexel(*image, {0.5f, 0.5f}, true)->x, 0.2140f, 1e-3f);
  EXPECT_NEAR(readTexel(*image, {0.5f, 0.5f}, false)->x, 0.5f, 1e-6f);             // data as it is
  EXPECT_NEAR(readTexel(*image, {0.75f, 0.5f}, true)->w, 128.0f / 255.0f, 1e-6f);  // alpha never decoded
  // it wraps: a quarter past the right edge is the left texel's centre
  EXPECT_NEAR(readTexel(*image, {1.25f, 0.5f}, true)->x, 0.0f, 1e-6f);
  // a block-compressed image can't be read here
  fv::scene::Image packed{.format = VK_FORMAT_BC7_SRGB_BLOCK, .width = 4, .height = 4};
  packed.levels.emplace_back(16, std::byte{0});
  EXPECT_FALSE(readTexel(packed, {0.5f, 0.5f}, true));
}

TEST(SurfaceSample, AHitsMaterialIsItsFactorsTimesItsTexturesAtThePointMet) {
  Material material{.name      = "Panel",
                    .alpha     = Material::Alpha::Blend,
                    .baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f),
                    .metallic  = 0.25f,
                    .roughness = 0.8f};
  material.baseColorTexture = {.image = 0};
  material.emissive         = glm::vec3(2.0f, 1.0f, 0.0f);
  material.emitsFrontOnly   = true;
  material.ior              = 1.33f;
  RenderScene scene         = quad(material);
  scene.images              = {twoTexels(VK_FORMAT_R8G8B8A8_SRGB)};
  // the first triangle's point at (0.75, 0.25): its corners 0, 1, 2 at shares 0.25, 0.5, 0.25
  const auto front = sampleSurface(scene, 0, 0, {0.5f, 0.25f}, glm::vec3(2.75f, 0.25f, 5.0f));
  ASSERT_TRUE(front);
  EXPECT_LT(glm::distance(front->position, glm::vec3(2.75f, 0.25f, 0.0f)), 1e-6f);
  EXPECT_LT(glm::distance(front->uv, glm::vec2(0.75f, 0.25f)), 1e-6f);
  EXPECT_TRUE(front->front);
  EXPECT_NEAR(front->baseColor.x, 0.5f, 1e-6f);  // the white texel, times its factor
  EXPECT_NEAR(front->opacity, 128.0f / 255.0f, 1e-6f);
  EXPECT_FLOAT_EQ(front->metallic, 0.25f);
  EXPECT_FLOAT_EQ(front->roughness, 0.8f);
  EXPECT_FLOAT_EQ(front->ior, 1.33f);
  EXPECT_EQ(front->emission, glm::vec3(2.0f, 1.0f, 0.0f));
  EXPECT_EQ(front->normal, glm::vec3(0, 0, 1));
  // from behind: its normal turned to the eye, and an emitter off its front alone gives nothing
  const auto back = sampleSurface(scene, 0, 0, {0.5f, 0.25f}, glm::vec3(2.75f, 0.25f, -5.0f));
  ASSERT_TRUE(back);
  EXPECT_FALSE(back->front);
  EXPECT_EQ(back->normal, glm::vec3(0, 0, -1));
  EXPECT_EQ(back->emission, glm::vec3(0.0f));
  // past the scene's
  EXPECT_FALSE(sampleSurface(scene, 1, 0, {}, {}));
  EXPECT_FALSE(sampleSurface(scene, 0, 2, {}, {}));
}

TEST(SurfaceSample, ATextureItCantReadIsSaidAndItsFactorStands) {
  Material material{.baseColor = glm::vec4(0.3f, 0.3f, 0.3f, 1.0f)};
  material.baseColorTexture = {.image = 0};
  RenderScene      scene    = quad(material);
  fv::scene::Image packed{.format = VK_FORMAT_BC7_SRGB_BLOCK, .width = 4, .height = 4};
  packed.levels.emplace_back(16, std::byte{0});
  scene.images      = {std::make_shared<const fv::scene::Image>(std::move(packed))};
  const auto sample = sampleSurface(scene, 0, 1, {0.2f, 0.2f}, glm::vec3(0, 0, 5));
  ASSERT_TRUE(sample);
  EXPECT_FLOAT_EQ(sample->baseColor.x, 0.3f);
  ASSERT_EQ(sample->unread.size(), 1u);
  EXPECT_EQ(sample->unread[0], "base colour");
}
