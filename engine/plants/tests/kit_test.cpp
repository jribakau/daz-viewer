#include "engine/plants/kit.hpp"
#include "engine/plants/tests/kit_fixture.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>

#include <chrono>
#include <cstdio>

namespace fv::plants {
namespace {

using test::TempDir;
using test::writeKit;
using test::writeText;

TEST(PlantsKit, AFolderWithNoListHasNoKitAndSaysSo) {
  TempDir    dir("fv-kit-none");
  const auto kit = readKitList(dir.path);
  ASSERT_FALSE(kit);
  EXPECT_TRUE(kit.error().missing);
  EXPECT_EQ(kitStatus(dir.path), KitStatus{});
  // one that is there and isn't a kit is a fault, said
  writeText(dir.path / kKitFile, "{\"plants\": 3}");
  const auto bad = readKitList(dir.path);
  ASSERT_FALSE(bad);
  EXPECT_FALSE(bad.error().missing);
  EXPECT_NE(bad.error().what.find("lists no plants"), std::string::npos);
}

TEST(PlantsKit, ItsListIsReadWithTheUsersOwnBesideIt) {
  TempDir dir("fv-kit-list");
  writeKit(dir.path, {{"grass", 1}, {"tree", 2}}, kKitRecipe);
  writeText(dir.path / kKitLocalFile, R"({"plants": [{"role": "tree", "file": "mine/willow.gltf", "heaviest": 5}]})");
  const auto kit = readKitList(dir.path);
  ASSERT_TRUE(kit) << kit.error().what;
  ASSERT_EQ(kit->plants.size(), 3u);
  EXPECT_EQ(kit->recipe, kKitRecipe);
  EXPECT_EQ(kit->plants[0].role, "grass");
  EXPECT_EQ(kit->plants[2].file, dir.path / "mine" / "willow.gltf");
  EXPECT_EQ(kit->plants[2].heaviest, 5u);
  EXPECT_EQ(kit->of("tree").size(), 2u);
  EXPECT_TRUE(kit->of("fern").empty());
  // its grounds: a tint given, the drier drifts' as it; a map under the folder
  const KitGround& meadow = kit->ground.at("meadow");
  EXPECT_FLOAT_EQ(meadow.tile, 2.5f);
  EXPECT_EQ(meadow.tintDry, meadow.tint);
  EXPECT_LT(meadow.tintWoods.x, 0.0f);
  EXPECT_NEAR(meadow.albedo.y, 0.058f, 1e-6f);
  EXPECT_EQ(kit->ground.at("rock").diffuse, dir.path / "rock" / "rock_diff.png");
  EXPECT_TRUE(kit->ground.at("meadow").diffuse.empty());
}

TEST(PlantsKit, APathOutOfTheFolderIsRefused) {
  TempDir dir("fv-kit-out");
  for(const char* bad : {"../a.gltf", "a/../../b.gltf", "/etc/passwd", "C:/a.gltf", "a\\\\b.gltf", ""}) {
    writeText(dir.path / kKitFile, std::string(R"({"plants": [{"role": "tree", "file": ")") + bad + R"("}]})");
    EXPECT_FALSE(readKitList(dir.path)) << bad;
  }
}

TEST(PlantsKit, ItsStatusSaysWhetherItIsThisBuildsAndHoldsTheGrownFirs) {
  TempDir dir("fv-kit-status");
  writeKit(dir.path, {{"tree", 1}}, kKitRecipe);
  EXPECT_EQ(kitStatus(dir.path), (KitStatus{.ready = true}));
  writeKit(dir.path, {{"tree", 1}, {kGrownRole, 1}}, kKitRecipe);
  EXPECT_EQ(kitStatus(dir.path), (KitStatus{.ready = true, .mature = true}));
  // another recipe's kit only needs bringing up to date
  writeKit(dir.path, {{"tree", 1}}, kKitRecipe - 1);
  EXPECT_EQ(kitStatus(dir.path), (KitStatus{.stale = true}));
}

TEST(PlantsKit, EveryNodeThatDrawsIsAVariantWithItsOwnTurnAndScale) {
  TempDir dir("fv-kit-plant");
  writeKit(dir.path, {{"shrub", 3}}, kKitRecipe);
  const auto kit = readKitList(dir.path);
  ASSERT_TRUE(kit);
  const auto plant = readPlant(kit->plants[0]);
  ASSERT_TRUE(plant) << plant.error();
  EXPECT_EQ(plant->role, "shrub");
  ASSERT_EQ(plant->variants.size(), 3u);
  EXPECT_EQ(plant->variants[0].triangles, 1u);
  EXPECT_EQ(plant->variants[2].triangles, 3u);
  // the second's place in its file is dropped, its scale kept
  const PlantModel::Variant& second = plant->variants[1];
  EXPECT_EQ(glm::vec3(second.base[3]), glm::vec3(0.0f));
  EXPECT_NEAR(glm::length(glm::vec3(second.base[0])), 2.0f, 1e-5f);
  EXPECT_NEAR(second.height, 2.0f, 1e-5f);
  EXPECT_NEAR(second.halfWidth, 4.0f, 1e-5f);
  EXPECT_NEAR(plant->variants[0].halfWidth, 1.0f, 1e-5f);
  EXPECT_EQ(plant->materials.size(), 1u);
  EXPECT_GT(plant->bytes(), 0u);
  // a variant heavier than the kit lets through is left out
  KitPlant light     = kit->plants[0];
  light.heaviest     = 2;
  const auto trimmed = readPlant(light);
  ASSERT_TRUE(trimmed);
  EXPECT_EQ(trimmed->variants.size(), 2u);
  // one that can't be read says so, by its file
  KitPlant   none{.role = "rock", .file = dir.path / "none.gltf"};
  const auto missing = readPlant(none);
  ASSERT_FALSE(missing);
  EXPECT_NE(missing.error().find("none.gltf"), std::string::npos);
}

TEST(PlantsKit, AGroundWithNoMapsIsItsColour) {
  KitGround ground;
  ground.color = glm::vec3(0.3f, 0.2f, 0.1f);
  std::vector<std::string> notes;
  const GroundMaps         maps = readGround(ground, "meadow", notes);
  EXPECT_TRUE(notes.empty());
  EXPECT_TRUE(maps.images().empty());
  EXPECT_EQ(glm::vec3(maps.material.baseColor), ground.color);
  EXPECT_FALSE(maps.material.baseColorTexture.image);
  // a map that isn't there is said, and left out
  ground.diffuse           = std::filesystem::temp_directory_path() / "fv-no-such-ground-map.png";
  const GroundMaps without = readGround(ground, "meadow", notes);
  EXPECT_EQ(notes.size(), 1u);
  EXPECT_FALSE(without.material.baseColorTexture.image);
}

// The kit the old app fetched (FV_BACKDROP_KIT names its folder, assets/backdrop): its list read whole, and the
// lightest plants of a meadow read, timed
TEST(PlantsKit, TheRealKitIsRead) {
  const std::filesystem::path folder = test::environment("FV_BACKDROP_KIT");
  if(folder.empty())
    GTEST_SKIP() << "FV_BACKDROP_KIT names the kit's folder";
  const auto kit = readKitList(folder);
  ASSERT_TRUE(kit) << kit.error().what;
  EXPECT_EQ(kitStatus(folder).ready, kit->recipe == kKitRecipe);
  for(const char* role : {"grass", "flower", "fern", "shrub", "rock", "tree", "sapling"})
    EXPECT_FALSE(kit->of(role).empty()) << role;
  for(const char* ground : {"meadow", "forest", "rock", "sand", "snow"})
    EXPECT_TRUE(kit->ground.contains(ground)) << ground;
  for(const char* role : {"grass", "flower", "shrub"}) {
    const auto started = std::chrono::steady_clock::now();
    const auto plant   = readPlant(*kit->of(role).front());
    ASSERT_TRUE(plant) << plant.error();
    EXPECT_FALSE(plant->variants.empty()) << role;
    std::printf("%s: %zu variants, %.1f MB, read in %.0f ms\n", role, plant->variants.size(), double(plant->bytes()) / 1e6,
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
  }
}

}  // namespace
}  // namespace fv::plants
