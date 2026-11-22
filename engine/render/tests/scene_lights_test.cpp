#include "engine/render/scene_lights.hpp"

#include "engine/scene/color.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>
#include <vulkan/vulkan_core.h>

#include <cmath>

using fv::render::gatherLights;
using fv::render::layOutBlases;
using fv::scene::RenderScene;

namespace {

// A unit quad of two triangles at z = 0, as three parts: one that gives off no light and one that
// gives off white from both sides, placed once together, and a triangle of the quad giving off twice
// that from its front alone through a texture of mean 0.5, placed twice, the second twice as large
RenderScene emitting() {
  RenderScene scene;
  scene.materials.resize(3);
  scene.materials[1].emissive        = glm::vec3(1.0f);
  scene.materials[2].emissive        = glm::vec3(2.0f);
  scene.materials[2].emitsFrontOnly  = true;
  scene.materials[2].emissiveTexture = {.image = 0u};
  scene.vertices.push_back({.positions = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}}});
  scene.parts = {{.vertices = 0, .indices = {0, 1, 2, 0, 2, 3}, .material = 0},
                 {.vertices = 0, .indices = {0, 1, 2, 0, 2, 3}, .material = 1},
                 {.vertices = 0, .indices = {0, 1, 2}, .material = 2}};
  scene.placements = {{.part = 0},
                      {.part = 1},
                      {.part = 2, .toWorld = glm::translate(glm::mat4(1.0f), glm::vec3(5, 0, 0))},
                      {.part = 2, .toWorld = glm::scale(glm::translate(glm::mat4(1.0f), glm::vec3(10, 0, 0)), glm::vec3(2.0f))}};
  return scene;
}

float areaOf(const fv::render::shaderio::GpuEmitter& e) {
  return 0.5f * glm::length(glm::cross(glm::vec3(e.p1) - glm::vec3(e.p0), glm::vec3(e.p2) - glm::vec3(e.p0)));
}

}  // namespace

TEST(SceneLights, AHitFindsItsOwnTriangleFromItsInstanceItsPartAndItsIndex) {
  const RenderScene scene   = emitting();
  const auto        layout  = layOutBlases(scene);
  const glm::vec3   means[] = {glm::vec3(0.5f)};
  const auto        lights  = gatherLights(scene, layout, means);
  ASSERT_EQ(lights.emitters.size(), 4u);  // the white quad's two, and the triangle's twice
  ASSERT_EQ(lights.instanceEmitters.size(), layout.instances.size());
  for(size_t i = 0; i < layout.instances.size(); ++i) {
    const auto& instance = layout.instances[i];
    const auto& blas     = layout.blases[instance.blas];
    for(size_t g = 0; g < blas.parts.size(); ++g) {
      const auto& part = scene.parts[blas.parts[g]];
      if(!scene.materials[part.material].emits())
        continue;
      ASSERT_NE(lights.instanceEmitters[i], fv::render::shaderio::kNoEmitter);
      for(size_t t = 0; t < part.triangleCount(); ++t) {
        const auto& e = lights.emitters.at(lights.instanceEmitters[i] + lights.entryEmitters[blas.firstEntry + g] + t);
        EXPECT_EQ(e.material, part.material);
        for(int k = 0; k < 3; ++k) {
          const glm::vec3 corner =
              glm::vec3(instance.toWorld * glm::vec4(scene.vertices[0].positions[part.indices[t * 3 + k]], 1.0f));
          const glm::vec4 at = k == 0 ? e.p0 : k == 1 ? e.p1 : e.p2;
          EXPECT_EQ(glm::vec3(at), corner);
        }
      }
    }
  }
}

TEST(SceneLights, ATriangleIsDrawnByItsPowerAndItsPdfIsItsShareOfIt) {
  const RenderScene scene   = emitting();
  const glm::vec3   means[] = {glm::vec3(0.5f)};
  const auto        lights  = gatherLights(scene, layOutBlases(scene), means);
  // power: the white quad's triangles 1 x 2 sides x 0.5 each; the triangle 2 x 0.5 x 1 side x 0.5,
  // and four times that where it is twice as large
  const float         total = 1.0f + 1.0f + 0.5f + 2.0f;
  const auto          n     = lights.emitters.size();
  std::vector<double> drawn(n, 0.0);
  float               shares = 0.0f;
  for(size_t i = 0; i < n; ++i) {
    const auto& e = lights.emitters[i];
    drawn[i] += e.p0.w / double(n);
    drawn[e.alias] += (1.0 - e.p0.w) / double(n);
    shares += e.p1.w * areaOf(e);
  }
  EXPECT_NEAR(shares, 1.0f, 1e-5f);
  for(size_t i = 0; i < n; ++i) {
    const auto& e     = lights.emitters[i];
    const float power = e.material == 1 ? 1.0f : areaOf(e) * 1.0f;  // the triangle's: area x 2 x 0.5
    EXPECT_NEAR(drawn[i], power / total, 1e-5) << i;
    EXPECT_NEAR(e.p1.w * areaOf(e), power / total, 1e-5f) << i;
  }
}

TEST(SceneLights, ASceneThatGivesOffNoLightHasNoTable) {
  RenderScene scene = emitting();
  for(auto& m : scene.materials)
    m.emissive = glm::vec3(0.0f);
  const auto lights = gatherLights(scene, layOutBlases(scene), {});
  EXPECT_TRUE(lights.emitters.empty());
  for(const uint32_t first : lights.instanceEmitters)
    EXPECT_EQ(first, fv::render::shaderio::kNoEmitter);
}

TEST(SceneLights, ALightCarriesItsConesAndItsSizeAsTheShaderTakesThem) {
  RenderScene scene;
  using Type = fv::scene::Light::Type;
  scene.lights = {{.light = {.type = Type::Spot, .color = {1, 0.5f, 0}, .intensity = 20, .size = 0.1f, .innerCone = 0.2f, .outerCone = 0.5f},
                   .position  = {1, 2, 3},
                   .direction = {0, -1, 0}},
                  {.light = {.type = Type::Directional, .intensity = 3, .size = 0.01f}, .direction = {0, 0, -1}},
                  // an inner cone past the outer is taken as the outer
                  {.light = {.type = Type::Spot, .innerCone = 0.9f, .outerCone = 0.4f}}};
  const auto lights = gatherLights(scene, layOutBlases(scene), {});
  ASSERT_EQ(lights.lights.size(), 3u);
  const auto& spot = lights.lights[0];
  EXPECT_EQ(spot.type, fv::render::shaderio::kLightSpot);
  EXPECT_EQ(glm::vec4(spot.position), glm::vec4(1, 2, 3, 0.1f));
  EXPECT_EQ(glm::vec3(spot.intensity), glm::vec3(20, 10, 0));
  EXPECT_FLOAT_EQ(spot.cosInner, std::cos(0.2f));
  EXPECT_FLOAT_EQ(spot.cosOuter, std::cos(0.5f));
  const auto& sun = lights.lights[1];
  EXPECT_EQ(sun.type, fv::render::shaderio::kLightDirectional);
  EXPECT_NEAR(sun.direction.w, 1.0 - std::cos(0.01), 1e-9);
  EXPECT_FLOAT_EQ(lights.lights[2].cosInner, std::cos(0.4f));
}

TEST(SceneLights, APhotometricWebGoesInOnceHoweverManyLightsItShapes) {
  RenderScene scene;
  using Type        = fv::scene::Light::Type;
  auto web          = std::make_shared<fv::scene::LightProfile>();
  web->samples      = std::vector<float>(fv::scene::LightProfile::kSamples, 0.5f);
  web->samples[0]   = 1.0f;
  auto other        = std::make_shared<fv::scene::LightProfile>();
  scene.lights      = {{.light = {.type = Type::Point, .profile = web}},
                       {.light = {.type = Type::Point}},
                       {.light = {.type = Type::Spot, .profile = other}},
                       {.light = {.type = Type::Point, .profile = web}},
                       // a directional light has no web to read: it lights a whole side alike
                       {.light = {.type = Type::Directional, .profile = web}}};
  const auto lights = gatherLights(scene, layOutBlases(scene), {});
  using fv::render::shaderio::kNoProfile;
  using fv::render::shaderio::kProfileSamples;
  ASSERT_EQ(lights.profiles.size(), 2u * kProfileSamples);
  EXPECT_EQ(lights.lights[0].profile, 0u);
  EXPECT_EQ(lights.lights[1].profile, kNoProfile);
  EXPECT_EQ(lights.lights[2].profile, kProfileSamples);
  EXPECT_EQ(lights.lights[3].profile, 0u);
  EXPECT_EQ(lights.lights[4].profile, kNoProfile);
  EXPECT_FLOAT_EQ(lights.profiles[0], 1.0f);
  EXPECT_FLOAT_EQ(lights.profiles[1], 0.5f);
  EXPECT_FLOAT_EQ(lights.profiles[kProfileSamples], 1.0f);  // the other's, even
}

TEST(SceneLights, AnImagesMeanIsItsSmallestLevelsInLinearLight) {
  fv::scene::Image image;
  image.format = VK_FORMAT_R8G8B8A8_SRGB;
  image.width  = 2;
  image.height = 1;
  image.levels = {std::vector<std::byte>(8, std::byte(0)), {std::byte(188), std::byte(0), std::byte(255), std::byte(255)}};
  const glm::vec3 mean = fv::render::imageMean(image);
  const glm::vec3 want = fv::scene::linearFromSrgb(0xbc00ff);
  EXPECT_NEAR(mean.x, want.x, 1e-6f);
  EXPECT_NEAR(mean.y, 0.0f, 1e-6f);
  EXPECT_NEAR(mean.z, 1.0f, 1e-6f);
  // read through its swizzle; a format it can't read is white
  image.swizzle = {2, 2, 2, 3};
  EXPECT_NEAR(fv::render::imageMean(image).x, 1.0f, 1e-6f);
  image.format = VK_FORMAT_BC7_SRGB_BLOCK;
  EXPECT_EQ(fv::render::imageMean(image), glm::vec3(1.0f));
}
