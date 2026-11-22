#include "engine/plants/land.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <set>

namespace fv::plants {
namespace {

using Kind = scene::Backdrop::Kind;

Land meadow(double clearing = 5.0) {
  return {.kind = Kind::Meadow, .seed = 1, .size = 60.0, .density = 1.0, .relief = 1.0, .clearing = clearing};
}

TEST(PlantsLand, ItsHashIsTheOldRenderers) {
  // the old fv_backdrop.cpp's PCG mix, worked out apart: the same seed plants the same land
  EXPECT_EQ(mix(0), 129708002u);
  EXPECT_EQ(mix(1), 2831084092u);
  EXPECT_EQ(mix(12345), 4099845390u);
  EXPECT_EQ(hash(1, 1000, 3, 4), 3480337337u);
  EXPECT_EQ(hash(7, 5000, 0, 0), 2153057456u);
  EXPECT_FLOAT_EQ(unit(hash(1, 1000, 3, 4)), 0.8103291392326355f);
  EXPECT_NEAR(coverLevel(0.5f), 0.5f, 1e-6f);
  EXPECT_LT(coverLevel(0.9f), coverLevel(0.1f));  // more of the ground, a lower level
}

TEST(PlantsLand, OnlyAMeadowOrAForestIsPlanted) {
  scene::Backdrop b;
  EXPECT_FALSE(planted(landOf(b, 5.0)));
  b.kind = Kind::Planet;
  EXPECT_FALSE(planted(landOf(b, 5.0)));
  b.kind          = Kind::Forest;
  b.size          = 80.0;
  const Land land = landOf(b, 12.0);
  EXPECT_TRUE(planted(land));
  EXPECT_EQ(land.size, 80.0);
  EXPECT_EQ(land.clearing, 12.0);
  EXPECT_EQ(height(Land{}, 100.0f, 50.0f), 0.0f);
}

TEST(PlantsLand, TheGroundIsLevelWhereTheFiguresStandAndRollsBeyond) {
  const Land land = meadow(20.0);
  EXPECT_EQ(height(land, 0.0f, 0.0f), 0.0f);
  EXPECT_EQ(height(land, 19.0f, 0.0f), 0.0f);
  float most = 0.0f;
  for(float d = 100.0f; d < 3000.0f; d += 50.0f)
    most = std::max(most, std::abs(height(land, d, 0.3f * d)));
  EXPECT_GT(most, 1.0f) << "hills beyond the clearing";
  Land flat   = land;
  flat.relief = 0.0;
  EXPECT_EQ(height(flat, 500.0f, 200.0f), 0.0f);
  // twice the relief, twice the height
  Land hilly   = land;
  hilly.relief = 2.0;
  EXPECT_NEAR(height(hilly, 400.0f, 100.0f), 2.0f * height(land, 400.0f, 100.0f), 1e-3f);
}

TEST(PlantsLand, WhatStandsOnTheGroundStandsOnItsMesh) {
  const Land    land = meadow();
  const Terrain t    = terrain(land, 2.5f);
  ASSERT_FALSE(t.positions.empty());
  EXPECT_EQ(t.positions.size(), t.normals.size());
  EXPECT_EQ(t.positions.size(), t.uvs.size());
  EXPECT_EQ(t.positions.size(), t.shades.size());
  EXPECT_EQ(t.positions.size(), t.woods.size());
  EXPECT_EQ(t.indices.size() % 3, 0u);
  // at the mesh's vertices the ground as drawn is the height; between them, flat across a triangle
  for(size_t i = 1; i < t.positions.size(); i += 997) {
    const glm::vec3& p = t.positions[i];
    EXPECT_NEAR(groundAt(land, p.x, p.z), p.y, 1e-2f + 1e-4f * std::abs(p.y)) << i;
  }
  // texture coordinates tile every 2.5 m; every normal points up
  EXPECT_NEAR(t.uvs[1].x * 2.5f, t.positions[1].x, 1e-4f);
  for(const glm::vec3& n : t.normals)
    ASSERT_GT(n.y, 0.0f);
}

TEST(PlantsLand, StandingKeepsTheLandClearOfWhatIsOverIt) {
  Standing standing(glm::vec2(-10.0f), glm::vec2(10.0f));
  EXPECT_TRUE(standing.empty());
  // a slab a metre over the floor from (2, 2) to (6, 6): over the ground and covering it
  standing.add({2, 1, 2}, {6, 1, 2}, {6, 1, 6});
  standing.add({2, 1, 2}, {6, 1, 6}, {2, 1, 6});
  EXPECT_FALSE(standing.empty());
  EXPECT_TRUE(standing.over(4.0f, 4.0f, 0.1f));
  EXPECT_TRUE(standing.over(1.0f, 4.0f, 1.5f));
  EXPECT_FALSE(standing.over(-4.0f, -4.0f, 1.0f));
  EXPECT_NEAR(standing.covered(2.5f, 2.5f, 5.5f, 5.5f), 1.0f, 1e-6f);
  EXPECT_NEAR(standing.covered(-6.0f, -6.0f, -2.0f, -2.0f), 0.0f, 1e-6f);
  EXPECT_NEAR(standing.reach(), std::sqrt(72.0f), 1.0f);
  // the ground level a few metres past it, in steps of ten
  EXPECT_EQ(levelFor(standing), 20.0);
  EXPECT_EQ(levelFor(Standing{}), double(kClearing));
  // a roof high over the floor is over the ground but covers no grass
  Standing roof(glm::vec2(-10.0f), glm::vec2(10.0f));
  roof.add({2, 3, 2}, {6, 3, 2}, {6, 3, 6});
  roof.add({2, 3, 2}, {6, 3, 6}, {2, 3, 6});
  EXPECT_TRUE(roof.over(4.0f, 4.0f, 0.1f));
  EXPECT_EQ(roof.covered(2.5f, 2.5f, 5.5f, 5.5f), 0.0f);
  // nor is a bird far over everything
  Standing bird(glm::vec2(-10.0f), glm::vec2(10.0f));
  bird.add({2, 40, 2}, {6, 40, 2}, {6, 40, 6});
  EXPECT_TRUE(bird.empty());
  // a plant whose crown reaches over it goes; a far one stays
  const std::vector<glm::mat4> placed = {glm::translate(glm::mat4(1.0f), glm::vec3(4, 0, 4)),
                                         glm::translate(glm::mat4(1.0f), glm::vec3(-8, 0, -8))};
  EXPECT_EQ(clearOf(standing, placed, 1.0f).size(), 1u);
  EXPECT_TRUE(tileTaken(standing, 2.0f, 1, 1));
  EXPECT_FALSE(tileTaken(standing, 2.0f, -3, -3));
}

TEST(PlantsLand, TheGrassCoversTheGroundOnceRoundEachFocus) {
  const Land                 land = meadow();
  const std::array<Focus, 2> foci{Focus(0.0f), Focus(30.0f, 1.7f, -10.0f)};
  const std::vector<Tile>    tiles = grassTiles(land, foci);
  ASSERT_FALSE(tiles.empty());
  const auto covers = grassCovers(land);
  // every tile as the thick cells it covers: none covered twice
  std::set<std::pair<int32_t, int32_t>> cells;
  size_t                                thick = 0;
  for(const Tile& t : tiles) {
    const int32_t n = int32_t(covers[t.level].tile / covers[0].tile);
    for(int32_t z = 0; z < n; z++)
      for(int32_t x = 0; x < n; x++)
        ASSERT_TRUE(cells.insert({t.x * n + x, t.z * n + z}).second) << "covered twice";
    thick += t.level == 0;
  }
  EXPECT_GT(thick, 0u) << "thick grass underfoot";
  // the thick grass is near a focus; the sparse reaches about as far as the last reach
  const auto reach = grassReach(land);
  for(const Tile& t : tiles)
    if(t.level == 0) {
      const glm::vec2 c((float(t.x) + 0.5f) * covers[0].tile, (float(t.z) + 0.5f) * covers[0].tile);
      const float     d = std::min(glm::length(c), glm::length(c - glm::vec2(30.0f, -10.0f)));
      EXPECT_LT(d, reach[1] * kStaysSplit + 2.0f * covers[2].tile);
    }
  // asked again with what was laid, the same: a view that hovers changes nothing
  EXPECT_EQ(grassTiles(land, foci, tiles), tiles);
  // a camera high in the air has none under it
  const std::array<Focus, 1> high{Focus(0.0f, 10000.0f, 0.0f)};
  EXPECT_TRUE(grassTiles(land, high).empty());
}

TEST(PlantsLand, DriftsLieInTheGrassNearWhereOneLooks) {
  const Land                 land = meadow();
  const std::array<Focus, 1> foci{Focus(0.0f)};
  const std::vector<Tile>    tiles = driftTiles(land, foci);
  ASSERT_FALSE(tiles.empty());
  const Drifts in = drifts(land);
  for(const Tile& t : tiles) {
    EXPECT_LE(t.level, 1);
    EXPECT_LT(glm::length(glm::vec2((float(t.x) + 0.5f) * in.covers[0].tile, (float(t.z) + 0.5f) * in.covers[0].tile)), in.reach);
  }
  // a forest's drifts are ferns, a meadow's flowers
  EXPECT_EQ(in.covers[0].role, "flower");
  Land forest = land;
  forest.kind = Kind::Forest;
  EXPECT_EQ(drifts(forest).covers[0].role, "fern");
}

TEST(PlantsLand, ALayersPlantsAreAboutAsManyAsItsDensityAndAlwaysTheSame) {
  const Land               land = meadow();
  const std::vector<Layer> all  = layers(land);
  ASSERT_EQ(all.size(), 5u);
  for(uint32_t i = 0; i < all.size(); i++) {
    const auto placed = scatter(land, all[i], i, 3);
    size_t     count  = 0;
    for(const auto& v : placed)
      count += v.size();
    const uint64_t expected = expectedCount(land, all[i]);
    EXPECT_NEAR(double(count), double(expected), 0.25 * double(expected) + 20.0) << all[i].role;
    EXPECT_EQ(scatter(land, all[i], i, 3), placed);
    // none nearer than its layer starts, each on the ground as drawn
    for(const auto& v : placed)
      for(const glm::mat4& m : v) {
        const glm::vec3 at(m[3]);
        EXPECT_GE(glm::length(glm::vec2(at.x, at.z)), all[i].from - 1e-3f);
        const float scale = glm::length(glm::vec3(m[0]));
        EXPECT_NEAR(at.y, groundAt(land, at.x, at.z) - all[i].sink * scale, 1e-3f);
      }
  }
  // mature woods add the grown firs, after the rest
  Land mature   = land;
  mature.mature = true;
  ASSERT_EQ(layers(mature).size(), 6u);
  EXPECT_EQ(layers(mature).back().role, "grown");
  // twice the density, about twice the plants
  Land thick    = land;
  thick.density = 2.0;
  EXPECT_NEAR(double(expectedCount(thick, all[1])), 2.0 * double(expectedCount(land, all[1])), 2.0);
}

TEST(PlantsLand, ATilesPlantsAreItsDensityOverItsSquare) {
  const auto covers = grassCovers(meadow());
  for(const Cover& cover : covers) {
    const auto placed = patch(1, cover, 2);
    size_t     count  = 0;
    for(const auto& v : placed)
      for(const glm::mat4& m : v) {
        count++;
        EXPECT_LE(std::abs(m[3].x), 0.5f * cover.tile);
        EXPECT_LE(std::abs(m[3].z), 0.5f * cover.tile);
        EXPECT_EQ(m[3].y, 0.0f);
      }
    const double expected = cover.perSquareMetre * double(cover.tile * cover.tile);
    EXPECT_NEAR(double(count), expected, 0.1 * expected) << cover.tile;
  }
  // in clumps, as many over fewer cells
  Cover clumped  = covers[1];
  clumped.clumps = 0.35f;
  size_t count   = 0;
  for(const auto& v : patch(1, clumped, 1))
    count += v.size();
  EXPECT_NEAR(double(count), clumped.perSquareMetre * 16.0, 0.15 * clumped.perSquareMetre * 16.0);
}

TEST(PlantsLand, ATileLiesOnTheGroundLeaningAsItDoes) {
  const Land  land = meadow();
  const Place at   = tilePlace(land, 2.0f, 100, 40, 0.02f);
  EXPECT_NEAR(at.position.x, 201.0f, 1e-4f);
  EXPECT_NEAR(at.position.z, 81.0f, 1e-4f);
  EXPECT_NEAR(at.position.y, groundAt(land, 201.0f, 81.0f) - 0.02f, 1e-4f);
  const glm::vec3 up = at.rotation * glm::vec3(0.0f, 1.0f, 0.0f);
  EXPECT_GT(up.y, 0.9f);
  // in the level clearing it stands straight up
  const Place level = tilePlace(land, 2.0f, 0, 0, 0.0f);
  EXPECT_NEAR((level.rotation * glm::vec3(0.0f, 1.0f, 0.0f)).y, 1.0f, 1e-5f);
}

TEST(PlantsLand, InACalmNothingSwaysAndInAWindItTurnsAboutItsBase) {
  const glm::mat4 place = glm::scale(glm::translate(glm::mat4(1.0f), glm::vec3(10.0f, 0.5f, 3.0f)), glm::vec3(1.3f));
  const Sway      tree  = swayOf("tree");
  EXPECT_TRUE(tree.any());
  EXPECT_FALSE(swayOf("rock").any());
  EXPECT_EQ(swayed(swayFrame(0.0, 90.0, 3.0), tree, place, place, glm::vec2(0.0f)), place);
  const glm::mat4 moved = swayed(swayFrame(30.0, 90.0, 3.0), tree, place, place, glm::vec2(0.0f));
  EXPECT_NE(moved, place);
  EXPECT_NEAR(glm::distance(glm::vec3(moved[3]), glm::vec3(place[3])), 0.0f, 1e-4f) << "its base stays";
  // its top leans by small angles, and further in a gale (four times the push at most)
  const glm::vec3 top = glm::vec3(moved * glm::vec4(0, 10, 0, 1)) - glm::vec3(place * glm::vec4(0, 10, 0, 1));
  EXPECT_LT(glm::length(top), 1.0f);
  // past its sway's end from the camera it stands
  EXPECT_EQ(swayed(swayFrame(30.0, 90.0, 3.0), tree, place, place, glm::vec2(1000.0f)), place);
}

TEST(PlantsLand, ItPlantsTheRolesOfItsKind) {
  const std::vector<std::string> m = roles(meadow());
  EXPECT_EQ(m, (std::vector<std::string>{"flower", "grass", "rock", "sapling", "shrub", "tree"}));
  Land forest                      = meadow();
  forest.kind                      = Kind::Forest;
  forest.mature                    = true;
  const std::vector<std::string> f = roles(forest);
  EXPECT_EQ(f, (std::vector<std::string>{"fern", "grass", "grown", "log", "rock", "sapling", "shrub", "stump", "tree"}));
  EXPECT_TRUE(roles(Land{}).empty());
}

TEST(PlantsLand, TheFarGroundIsAWoodWhereItsTreesThinOut) {
  const Land land = meadow();
  EXPECT_EQ(woods(land, 10.0f, 0.0f), 0.0f);
  float most = 0.0f;
  for(float d = 1500.0f; d < 7000.0f; d += 100.0f)
    most = std::max(most, woods(land, d, 0.0f));
  EXPECT_GT(most, 0.5f);
  for(float d = 1500.0f; d < 7000.0f; d += 300.0f)
    EXPECT_LE(woods(land, d, 0.0f), 1.0f);
}

}  // namespace
}  // namespace fv::plants
