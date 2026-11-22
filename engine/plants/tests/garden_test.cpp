#include "engine/plants/garden.hpp"
#include "engine/plants/tests/kit_fixture.hpp"

#include <gtest/gtest.h>

namespace fv::plants {
namespace {

using test::TempDir;
using test::writeKit;

std::vector<std::shared_ptr<const PlantModel>> modelsOf(const std::filesystem::path& dir) {
  const auto kit = readKitList(dir);
  EXPECT_TRUE(kit);
  std::vector<std::shared_ptr<const PlantModel>> out;
  for(const KitPlant& plant : kit->plants)
    out.push_back(std::make_shared<const PlantModel>(*readPlant(plant)));
  return out;
}

TEST(PlantsGarden, ItsModelsAreOneTableAndEachRoleItsVariants) {
  TempDir dir("fv-garden");
  writeKit(dir.path, {{"grass", 2}, {"tree", 3}, {"tree", 1}}, kKitRecipe);
  const auto   models = modelsOf(dir.path);
  const Garden garden = gardenOf(models);
  EXPECT_EQ(garden.materials.size(), 3u);
  EXPECT_EQ(garden.sets.size(), models[0]->sets.size() + models[1]->sets.size() + models[2]->sets.size());
  ASSERT_EQ(garden.roles.at("tree").size(), 4u);
  ASSERT_EQ(garden.roles.at("grass").size(), 2u);
  // a variant's parts are the garden's, of its own model's material and sets
  const Garden::Variant& last = garden.roles.at("tree").back();
  ASSERT_EQ(last.parts.size(), 1u);
  EXPECT_EQ(garden.parts[last.parts[0]].material, 2u);
  EXPECT_EQ(garden.sets[garden.parts[last.parts[0]].vertices], models[2]->sets[0]);
  // a riverside tree is drawn as a leafy one where the kit has none of its own
  EXPECT_EQ(garden.variantsOf("riverside"), nullptr);
  EXPECT_EQ(garden.variantsOf("riverside", "tree"), &garden.roles.at("tree"));
  EXPECT_GT(garden.meshBytes(), 0u);
}

TEST(PlantsGarden, ATileIsItsPlantsMergedIntoOneMesh) {
  TempDir dir("fv-garden-tile");
  writeKit(dir.path, {{"grass", 2}}, kKitRecipe);
  Garden       garden = gardenOf(modelsOf(dir.path));
  const size_t parts  = garden.parts.size();
  const Cover  cover{.role = "grass", .tile = 2.0f, .perSquareMetre = 20.0};
  const size_t tile = addTile(garden, cover, 1);
  ASSERT_EQ(tile, 0u);
  const Garden::Tile& t = garden.tiles[tile];
  // all its plants: one set, a part a material
  size_t placed = 0;
  for(const auto& v : patch(1, cover, 2))
    placed += v.size();
  EXPECT_EQ(t.plants, placed);
  ASSERT_EQ(t.parts.size(), 1u);
  EXPECT_EQ(garden.parts.size(), parts + 1);
  const scene::Part& merged = garden.parts[t.parts[0]];
  // each plant's triangles once: the variants' 1 and 2 triangles
  const auto counts = patch(1, cover, 2);
  EXPECT_EQ(merged.triangleCount(), counts[0].size() * 1 + counts[1].size() * 2);
  EXPECT_EQ(merged.material, 0u) << "untinted: its plants' own material";
  // a tinted cover draws with a tinted copy of the material
  Cover tinted           = cover;
  tinted.tint            = glm::vec3(0.8f, 0.75f, 0.45f);
  const size_t materials = garden.materials.size();
  const size_t second    = addTile(garden, tinted, 1);
  EXPECT_EQ(garden.materials.size(), materials + 1);
  const scene::Material& copy = garden.materials[garden.parts[garden.tiles[second].parts[0]].material];
  EXPECT_NEAR(copy.baseColor.y, 0.5f * 0.75f, 1e-6f);
  // a role the kit has none of makes an empty tile
  const size_t none = addTile(garden, Cover{.role = "fern"}, 1);
  EXPECT_TRUE(garden.tiles[none].parts.empty());
  EXPECT_EQ(garden.tiles[none].plants, 0u);
}

}  // namespace
}  // namespace fv::plants
