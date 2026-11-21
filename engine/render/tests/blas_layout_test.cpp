#include "engine/render/blas_layout.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cstring>
#include <tuple>

using fv::render::BlasLayout;
using fv::render::layOutBlases;
using fv::scene::RenderScene;

namespace {

RenderScene sceneOf(size_t parts, std::vector<std::pair<uint32_t, glm::mat4>> placements) {
  RenderScene scene;
  scene.parts.resize(parts);  // the layout reads only how parts are placed
  for(const auto& [part, toWorld] : placements)
    scene.placements.push_back({.part = part, .toWorld = toWorld});
  return scene;
}

glm::mat4 moved(float x) {
  return glm::translate(glm::mat4(1.0f), glm::vec3(x, 0, 0));
}

// (part, transform) for every placement the layout draws, and for every placement the scene has
using Drawn = std::vector<std::pair<uint32_t, std::vector<float>>>;
std::vector<float> bits(const glm::mat4& m) {
  std::vector<float> v(16);
  std::memcpy(v.data(), &m, sizeof(m));
  return v;
}
Drawn drawn(const BlasLayout& layout) {
  Drawn out;
  for(const auto& instance : layout.instances)
    for(const uint32_t part : layout.blases[instance.blas].parts)
      out.push_back({part, bits(instance.toWorld)});
  std::sort(out.begin(), out.end());
  return out;
}
Drawn placed(const RenderScene& scene) {
  Drawn out;
  for(const auto& p : scene.placements)
    out.push_back({p.part, bits(p.toWorld)});
  std::sort(out.begin(), out.end());
  return out;
}

void expectEntriesFollowTheBlases(const BlasLayout& layout) {
  for(const auto& blas : layout.blases)
    for(size_t g = 0; g < blas.parts.size(); ++g)
      EXPECT_EQ(layout.entries.at(blas.firstEntry + g), blas.parts[g]);
}

}  // namespace

TEST(BlasLayout, PartsPlacedOnceWhereTheSceneIsShareOneBlas) {
  const RenderScene scene  = sceneOf(4, {{0, glm::mat4(1)}, {1, glm::mat4(1)}, {2, glm::mat4(1)}, {3, glm::mat4(1)}});
  const auto        layout = layOutBlases(scene);
  ASSERT_EQ(layout.blases.size(), 1u);
  EXPECT_EQ(layout.blases[0].parts, (std::vector<uint32_t>{0, 1, 2, 3}));
  EXPECT_EQ(layout.instances.size(), 1u);
  EXPECT_EQ(drawn(layout), placed(scene));
  expectEntriesFollowTheBlases(layout);
}

TEST(BlasLayout, APartPlacedTwiceKeepsABlasOfItsOwnThatEachPlacementInstances) {
  const RenderScene scene  = sceneOf(3, {{0, glm::mat4(1)}, {1, moved(1)}, {1, moved(2)}, {2, glm::mat4(1)}});
  const auto        layout = layOutBlases(scene);
  ASSERT_EQ(layout.blases.size(), 2u);  // parts 0 and 2 together, part 1 alone
  const auto own = std::find_if(layout.blases.begin(), layout.blases.end(),
                                [](const auto& b) { return b.parts == std::vector<uint32_t>{1}; });
  ASSERT_NE(own, layout.blases.end());
  const auto ownIndex = uint32_t(own - layout.blases.begin());
  EXPECT_EQ(
      std::count_if(layout.instances.begin(), layout.instances.end(), [&](const auto& i) { return i.blas == ownIndex; }), 2);
  EXPECT_EQ(drawn(layout), placed(scene));
  expectEntriesFollowTheBlases(layout);
}

TEST(BlasLayout, PartsPlacedOnceAtDifferentTransformsShareBlasesByTransform) {
  const RenderScene scene  = sceneOf(4, {{0, moved(1)}, {1, moved(2)}, {2, moved(1)}, {3, moved(2)}});
  const auto        layout = layOutBlases(scene);
  ASSERT_EQ(layout.blases.size(), 2u);
  EXPECT_EQ(layout.blases[0].parts, (std::vector<uint32_t>{0, 2}));
  EXPECT_EQ(layout.blases[1].parts, (std::vector<uint32_t>{1, 3}));
  EXPECT_EQ(layout.instances.size(), 2u);
  EXPECT_EQ(drawn(layout), placed(scene));
  expectEntriesFollowTheBlases(layout);
}

TEST(BlasLayout, ASettlingStrandSetsPartsHaveABlasOfTheirOwn) {
  // parts 1 and 2 draw vertex set 1, the strands that settle; parts 0 and 3 the rest, where they are
  RenderScene scene       = sceneOf(4, {{0, glm::mat4(1)}, {1, glm::mat4(1)}, {2, glm::mat4(1)}, {3, glm::mat4(1)}});
  scene.parts[1].vertices = scene.parts[2].vertices = 1;
  scene.settling                                    = {{.vertices = 1}};
  const auto layout                                 = layOutBlases(scene);
  ASSERT_EQ(layout.blases.size(), 2u);
  EXPECT_EQ(layout.blases[0].parts, (std::vector<uint32_t>{0, 3}));
  EXPECT_FALSE(layout.blases[0].settles);
  EXPECT_EQ(layout.blases[1].parts, (std::vector<uint32_t>{1, 2}));
  EXPECT_TRUE(layout.blases[1].settles);
  EXPECT_EQ(drawn(layout), placed(scene));
  expectEntriesFollowTheBlases(layout);
}

TEST(BlasLayout, AnEmptySceneHasNothingToBuild) {
  const auto layout = layOutBlases(RenderScene{});
  EXPECT_TRUE(layout.blases.empty());
  EXPECT_TRUE(layout.instances.empty());
  EXPECT_TRUE(layout.entries.empty());
}
