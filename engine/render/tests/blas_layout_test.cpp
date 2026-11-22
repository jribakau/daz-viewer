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

TEST(BlasLayout, EachPropHasBlasesOfItsOwnWhereverItStands) {
  // two props' parts at the same transform: a BLAS each, so one moved leaves the other's as it is
  RenderScene scene        = sceneOf(4, {{0, glm::mat4(1)}, {1, glm::mat4(1)}, {2, glm::mat4(1)}, {3, glm::mat4(1)}});
  scene.placements[2].prop = scene.placements[3].prop = 7;
  const auto layout                                   = layOutBlases(scene);
  ASSERT_EQ(layout.blases.size(), 2u);
  EXPECT_EQ(layout.blases[0].parts, (std::vector<uint32_t>{0, 1}));
  EXPECT_EQ(layout.blases[1].parts, (std::vector<uint32_t>{2, 3}));
  EXPECT_EQ(drawn(layout), placed(scene));
  expectEntriesFollowTheBlases(layout);
}

TEST(BlasLayout, APosedVertexSetHasABlasOfItsOwn) {
  // parts 0 and 1 draw posed set 0 (a body's two surfaces), part 2 posed set 1 (a garment), part 3 a set
  // drawn as it is: the body, the garment and the rest apart, so a pose that moves one builds it alone
  RenderScene scene = sceneOf(4, {{0, glm::mat4(1)}, {1, glm::mat4(1)}, {2, glm::mat4(1)}, {3, glm::mat4(1)}});
  scene.vertices    = {fv::scene::Vertices{.posed = true}, fv::scene::Vertices{.posed = true}, fv::scene::Vertices{}};
  scene.parts[2].vertices = 1;
  scene.parts[3].vertices = 2;
  const auto layout       = layOutBlases(scene);
  ASSERT_EQ(layout.blases.size(), 3u);
  EXPECT_EQ(layout.blases[0].parts, (std::vector<uint32_t>{0, 1}));
  EXPECT_EQ(layout.blases[1].parts, (std::vector<uint32_t>{2}));
  EXPECT_EQ(layout.blases[2].parts, (std::vector<uint32_t>{3}));
  EXPECT_EQ(drawn(layout), placed(scene));
  expectEntriesFollowTheBlases(layout);
}

TEST(BlasLayout, AnEmptySceneHasNothingToBuild) {
  const auto layout = layOutBlases(RenderScene{});
  EXPECT_TRUE(layout.blases.empty());
  EXPECT_TRUE(layout.instances.empty());
  EXPECT_TRUE(layout.entries.empty());
}

namespace {
// Two props: prop 4's parts 0 and 1 placed once where the scene is (one BLAS together), prop 9's part
// 2 placed once there too (the same BLAS) and its part 3 placed twice (its own BLAS); each at a node
// of its own
RenderScene twoProps() {
  RenderScene scene = sceneOf(4, {{0, glm::mat4(1)}, {1, glm::mat4(1)}, {2, glm::mat4(1)}, {3, moved(1)}, {3, moved(2)}});
  const uint32_t props[] = {4, 4, 9, 9, 9};
  const uint32_t nodes[] = {0, 1, 0, 2, 3};
  for(size_t p = 0; p < scene.placements.size(); ++p) {
    scene.placements[p].prop      = props[p];
    scene.placements[p].node      = nodes[p];
    scene.placements[p].modelPart = uint32_t(p) * 2 + 1;  // its own, of its prop's model
  }
  return scene;
}
}  // namespace

TEST(BlasLayout, EveryInstancesGeometryDrawsOnePlacementAndEveryPlacementIsDrawnOnce) {
  const RenderScene scene  = twoProps();
  const auto        layout = layOutBlases(scene);
  std::vector<int>  drawnTimes(scene.placements.size(), 0);
  for(uint32_t i = 0; i < layout.instances.size(); ++i) {
    const auto& blas = layout.blases[layout.instances[i].blas];
    for(uint32_t g = 0; g < blas.parts.size(); ++g) {
      const uint32_t p = layout.placementOf(i, g);
      ASSERT_LT(p, scene.placements.size());
      ++drawnTimes[p];
      EXPECT_EQ(scene.placements[p].part, blas.parts[g]);                               // the part it draws
      EXPECT_EQ(bits(scene.placements[p].toWorld), bits(layout.instances[i].toWorld));  // where the placement has it
    }
  }
  EXPECT_EQ(drawnTimes, std::vector<int>(scene.placements.size(), 1));
}

TEST(BlasLayout, AHitSaysWhichPropNodeAndPartPlacedWhatItMet) {
  const RenderScene scene  = twoProps();
  const auto        layout = layOutBlases(scene);
  const auto        owners = hitOwners(layout, scene);
  ASSERT_EQ(owners.first.size(), layout.instances.size());
  EXPECT_EQ(owners.owners.size(), scene.placements.size());
  for(uint32_t i = 0; i < layout.instances.size(); ++i) {
    const auto& blas = layout.blases[layout.instances[i].blas];
    for(uint32_t g = 0; g < blas.parts.size(); ++g) {
      const auto&                placement = scene.placements[layout.placementOf(i, g)];
      const fv::render::HitOwner expected{.prop = placement.prop, .node = placement.node, .part = placement.modelPart};
      const std::optional<fv::render::HitOwner> owner = owners.at(i, g);
      ASSERT_TRUE(owner);
      EXPECT_EQ(*owner, expected);
    }
    EXPECT_FALSE(owners.at(i, uint32_t(blas.parts.size())));  // past its geometries
  }
  EXPECT_FALSE(owners.at(uint32_t(layout.instances.size()), 0));  // past the instances
  // each prop's parts at the world's origin have a BLAS of their own: no BLAS holds two props' geometries
  for(uint32_t i = 0; i < layout.instances.size(); ++i) {
    const auto& blas = layout.blases[layout.instances[i].blas];
    for(uint32_t g = 1; g < blas.parts.size(); ++g)
      EXPECT_EQ(owners.at(i, g)->prop, owners.at(i, 0)->prop);
  }
  EXPECT_TRUE(std::any_of(layout.blases.begin(), layout.blases.end(), [](const auto& b) { return b.parts.size() == 2; }));
}

TEST(BlasLayout, EachPartTableEntryIsItsPartsProp) {
  const RenderScene scene  = twoProps();
  const auto        layout = layOutBlases(scene);
  const auto        props  = entryProps(layout, scene);
  ASSERT_EQ(props.size(), layout.entries.size());
  const auto owners = hitOwners(layout, scene);
  // the GPU's entry (the instance's custom index, its BLAS's first entry, plus the geometry) agrees
  // with the CPU's owner of every hit
  for(uint32_t i = 0; i < layout.instances.size(); ++i) {
    const auto& blas = layout.blases[layout.instances[i].blas];
    for(uint32_t g = 0; g < blas.parts.size(); ++g)
      EXPECT_EQ(props[blas.firstEntry + g], owners.at(i, g)->prop);
  }
}

TEST(BlasLayout, ABlasIsRefittedUntilItsVerticesHaveMovedFarFromWhereItWasBuilt) {
  std::vector<glm::vec3> built;
  for(int i = 0; i < 100; ++i)
    built.push_back({float(i % 10), float(i / 10), 0.0f});  // a 9 x 9 grid
  // moved as one, however far: a refit's tree is as good as it was
  std::vector<glm::vec3> along = built;
  for(glm::vec3& p : along)
    p += glm::vec3(50.0f, 0.0f, 0.0f);
  EXPECT_FALSE(fv::render::movedFar(built, along));
  // a little bent (a slider's step): refitted
  std::vector<glm::vec3> bent = built;
  for(size_t i = 0; i < bent.size(); i += 2)
    bent[i].z += 0.1f;
  EXPECT_FALSE(fv::render::movedFar(built, bent));
  // half of it folded over: built again
  std::vector<glm::vec3> folded = built;
  for(glm::vec3& p : folded)
    if(p.x > 4.5f)
      p = {p.x, p.y, p.x - 4.5f};
  EXPECT_TRUE(fv::render::movedFar(built, folded));
  // another count of samples (another topology) can't say
  EXPECT_FALSE(fv::render::movedFar(built, std::vector<glm::vec3>(3)));
}

TEST(BlasLayout, ADragRefitsWhatItBuiltOrAPolishCompactedAndAPolishKeepsItRefittable) {
  using fv::render::BlasBefore;
  using fv::render::BlasMake;
  using fv::render::blasMakeOf;
  // nothing of it drawn: never moved, built compacted
  EXPECT_EQ(blasMakeOf(false, std::nullopt), BlasMake::Compacted);
  // drawn compacted and not refittable (it never moved): a drag's first step builds it to be refitted
  EXPECT_EQ(blasMakeOf(false, BlasBefore{.refittable = false}), BlasMake::Refittable);
  // drawn refittable, as a drag built it or as a polish compacted it: refitted, even on a later drag's first step
  EXPECT_EQ(blasMakeOf(false, BlasBefore{.refittable = true}), BlasMake::Refit);
  // gone far from where it was built: built again
  EXPECT_EQ(blasMakeOf(false, BlasBefore{.refittable = true, .movedFar = true}), BlasMake::Refittable);
  // a polish builds it again compacted, refittable still
  EXPECT_EQ(blasMakeOf(true, BlasBefore{.refittable = true}), BlasMake::Polished);
}

TEST(BlasLayout, WhatMayCastNoShadowIsAnInstanceOfItsOwn) {
  // a planet's grass (shadowless) placed once beside a prop's part at the same place: a BLAS each, its
  // instance flagged, so a shadow ray can leave it out by its mask
  RenderScene scene              = sceneOf(3, {{0, moved(0)}, {1, moved(0)}, {2, moved(1)}, {2, moved(2)}});
  scene.placements[1].shadowless = true;
  scene.placements[3].shadowless = true;
  const BlasLayout layout        = layOutBlases(scene);
  EXPECT_EQ(drawn(layout), placed(scene));
  ASSERT_EQ(layout.instances.size(), 4u);
  size_t flagged = 0;
  for(const auto& instance : layout.instances) {
    flagged += instance.shadowless;
    const uint32_t p = layout.placementOf(uint32_t(&instance - layout.instances.data()), 0);
    EXPECT_EQ(instance.shadowless, scene.placements[p].shadowless);
  }
  EXPECT_EQ(flagged, 2u);
}
