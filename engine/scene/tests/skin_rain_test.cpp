// Rain on a figure's skin (scene/skin_rain.*): the old renderer's rain_sim over a mesh, seeded, and the water
// tables the path tracer reads (packWater)
#include "engine/scene/skin_rain.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <map>
#include <numbers>
#include <vector>

using namespace fv::scene;

namespace {

// A closed sphere of `radius` metres about the origin, latitude by longitude, each vertex's texture coordinates
// its longitude and latitude; the top half of its triangles one material, the bottom half another
struct Sphere {
  std::vector<glm::vec3> positions;
  RainSurface            surface;
};

Sphere sphere(float radius, int rings, int segments) {
  Sphere                s;
  std::vector<uint32_t> tris;
  std::vector<float>    uv;
  std::vector<int32_t>  group;
  for(int r = 0; r <= rings; ++r)
    for(int k = 0; k <= segments; ++k) {
      const float theta = std::numbers::pi_v<float> * float(r) / float(rings);
      const float phi   = 2.0f * std::numbers::pi_v<float> * float(k) / float(segments);
      s.positions.emplace_back(radius * std::sin(theta) * std::cos(phi), radius * std::cos(theta),
                               radius * std::sin(theta) * std::sin(phi));
    }
  const auto at     = [&](int r, int k) { return uint32_t(r * (segments + 1) + k); };
  const auto corner = [&](int r, int k) {
    tris.push_back(at(r, k));
    uv.push_back(float(k) / float(segments));
    uv.push_back(float(r) / float(rings));
  };
  for(int r = 0; r < rings; ++r)
    for(int k = 0; k < segments; ++k) {
      const int32_t material = r < rings / 2 ? 0 : 1;
      // wound outward, as a skin is
      corner(r, k), corner(r + 1, k + 1), corner(r + 1, k);
      group.push_back(material);
      corner(r, k), corner(r, k + 1), corner(r + 1, k + 1);
      group.push_back(material);
    }
  s.surface = rainSurface(std::move(tris), std::move(uv), std::move(group));
  return s;
}

}  // namespace

TEST(SkinRain, TheSurfaceKnowsWhatLiesAcrossEachEdge) {
  // two triangles sharing their diagonal
  const RainSurface quad = rainSurface({0, 1, 2, 0, 2, 3}, std::vector<float>(12, 0.0f), {0, 0});
  ASSERT_EQ(quad.across.size(), 6u);
  EXPECT_EQ(quad.across[2], 3);  // the first's edge 2 (corner 2 to 0) is the second's edge 0 (0 to 2)
  EXPECT_EQ(quad.across[3], 2);
  EXPECT_EQ(quad.across[0], -1);  // an outer edge: nothing across
  EXPECT_EQ(quad.across[4], -1);
}

TEST(SkinRain, TheSameSeedLandsTheSameDrops) {
  const Sphere     s = sphere(0.3f, 24, 48);
  const RainInput  in{.posed = s.positions};
  const SkinRain   settings{.on = true, .amount = 0.6f, .timeS = 10.0f, .seed = 3};
  const RainResult first = simulateRain(s.surface, in, settings), again = simulateRain(s.surface, in, settings);
  ASSERT_GT(first.landed, 0);
  ASSERT_FALSE(first.beads.empty());
  ASSERT_EQ(first.beads.size(), again.beads.size());
  for(size_t i = 0; i < first.beads.size(); ++i) {
    EXPECT_EQ(first.beads[i].tri, again.beads[i].tri);
    EXPECT_EQ(first.beads[i].radius, again.beads[i].radius);
  }
  EXPECT_EQ(first.tracks.size(), again.tracks.size());
  // another seed lands other drops
  SkinRain other             = settings;
  other.seed                 = 4;
  const RainResult elsewhere = simulateRain(s.surface, in, other);
  bool             same      = elsewhere.beads.size() == first.beads.size();
  for(size_t i = 0; same && i < first.beads.size(); ++i)
    same = elsewhere.beads[i].tri == first.beads[i].tri;
  EXPECT_FALSE(same);
}

TEST(SkinRain, DropsLandOnTheTopAndRunDownTheSides) {
  const Sphere s = sphere(0.3f, 24, 48);
  const RainResult r = simulateRain(s.surface, {.posed = s.positions}, {.on = true, .amount = 1.0f, .timeS = 60.0f, .seed = 1});
  ASSERT_GT(r.landed, 100);
  EXPECT_GT(r.runs, 0);  // a downpour's beads grow heavy enough to run
  EXPECT_FALSE(r.tracks.empty());
  // the damp all over: the old renderer's, by the amount, reached in 8 s
  EXPECT_FLOAT_EQ(r.damp, 1.0f);
  // the most landed on the top half: the rain falls down, gusting at most 35 degrees off
  size_t top = 0;
  for(const RainBead& bead : r.beads)
    top += s.surface.group[bead.tri] == 0 ? 1 : 0;
  EXPECT_GT(top * 2, r.beads.size());
}

TEST(SkinRain, ItDriesOnceTheRainStops) {
  const Sphere     s = sphere(0.3f, 16, 32);
  const RainInput  in{.posed = s.positions};
  const RainResult wet   = simulateRain(s.surface, in, {.on = true, .amount = 0.6f, .timeS = 30.0f, .driedS = 0.0f});
  const RainResult dried = simulateRain(s.surface, in, {.on = true, .amount = 0.6f, .timeS = 30.0f, .driedS = 30.0f});
  EXPECT_LT(dried.beads.size(), wet.beads.size());  // the small beads gone first
  EXPECT_TRUE(dried.tracks.empty());                // the tracks in 25 s
  EXPECT_LT(dried.damp, wet.damp);
  const RainResult off = simulateRain(s.surface, in, {.on = false});
  EXPECT_TRUE(off.beads.empty());
  EXPECT_EQ(off.landed, 0);
}

TEST(SkinRain, SettingsAreHeldToTheirRanges) {
  const SkinRain held = SkinRain{.amount = 9.0f, .timeS = 0.0f, .driedS = -4.0f}.clamped();
  EXPECT_EQ(held.amount, SkinRain::kMostAmount);
  EXPECT_EQ(held.timeS, SkinRain::kLeastTimeS);
  EXPECT_EQ(held.driedS, 0.0f);
  EXPECT_EQ(SkinRain{.amount = std::nanf("")}.clamped().amount, SkinRain::kDefaultAmount);
}

TEST(SkinRain, TheTangentFrameTakesTextureOffsetsToMetres) {
  // a triangle of the xz plane whose texture coordinates are a metre a unit, u along x, v along z
  std::array<float, 4> m{};
  ASSERT_TRUE(uvToTangent({glm::dvec3(0, 0, 0), glm::dvec3(1, 0, 0), glm::dvec3(0, 0, 1)}, {{{0, 0}, {1, 0}, {0, 1}}}, m));
  EXPECT_NEAR(m[0], 1.0f, 1e-6f);  // du along the tangent
  EXPECT_NEAR(m[1], 0.0f, 1e-6f);
  EXPECT_NEAR(m[2], 0.0f, 1e-6f);
  EXPECT_NEAR(std::abs(m[3]), 1.0f, 1e-6f);  // dv along the bitangent, on dP/dv's side
  EXPECT_GT(m[3], 0.0f);
  EXPECT_FALSE(uvToTangent({glm::dvec3(0, 0, 0), glm::dvec3(1, 0, 0), glm::dvec3(2, 0, 0)}, {{{0, 0}, {1, 0}, {0, 1}}}, m));
}

TEST(SkinRain, EachMaterialHasItsWater) {
  const Sphere     s = sphere(0.3f, 24, 48);
  const RainInput  in{.posed = s.positions};
  const RainResult r = simulateRain(s.surface, in, {.on = true, .amount = 0.8f, .timeS = 20.0f, .seed = 2});
  const std::map<int32_t, WaterLayer> layers = waterLayers(s.surface, in, r);
  ASSERT_EQ(layers.size(), 2u);  // every material damp, beads or none
  EXPECT_EQ(layers.at(0).damp, r.damp);
  size_t items = 0;
  for(const auto& [material, layer] : layers)
    items += layer.items.size();
  EXPECT_EQ(items, r.beads.size() + r.tracks.size());
}

TEST(SkinRain, TheTablesFindEachDomeInItsCell) {
  WaterLayer layer{.damp = 0.5f};
  layer.items.push_back(
      {.a = {0.25f, 0.5f}, .b = {0.25f, 0.5f}, .toTangent = {0.1f, 0.0f, 0.0f, 0.1f}, .radius = 1e-3f, .height = 4e-4f});
  layer.items.push_back(
      {.a = {0.75f, 0.5f}, .b = {0.8f, 0.5f}, .toTangent = {0.1f, 0.0f, 0.0f, 0.1f}, .radius = 1e-3f, .height = 4e-4f});
  const std::pair<uint32_t, const WaterLayer*> placed[] = {{2u, &layer}, {9u, &layer}};  // the second past the materials
  const WaterTables tables = packWater(4, placed);
  ASSERT_EQ(tables.grids.size(), 4u);
  EXPECT_EQ(tables.grids[0].width, 0u);  // dry
  const WaterTables::Grid& grid = tables.grids[2];
  EXPECT_FLOAT_EQ(grid.damp, 0.5f);
  ASSERT_GT(grid.width, 0u);
  ASSERT_EQ(tables.items.size(), 2u);
  // the cell under the bead lists it
  const glm::ivec2 cell  = glm::ivec2(glm::floor((glm::vec2(0.25f, 0.5f) - grid.uvMin) * grid.cellsPerUv));
  const glm::uvec2 run   = tables.cells[grid.firstCell + uint32_t(cell.y) * grid.width + uint32_t(cell.x)];
  bool             found = false;
  for(uint32_t i = 0; i < run.y; ++i)
    found = found || tables.items[tables.refs[run.x + i]].a[0] == 0.25f;
  EXPECT_TRUE(found);
  EXPECT_LE(grid.width, kWaterCellsMost);
}
