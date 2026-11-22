// What the path tracer reads of the weather (render/weather.*): the haze's sphere and extinction as the old
// renderer's fillHaze made them, the ground's water by its mode, the rain where it lands, and the skin's water
// packed for the GPU
#include "engine/render/weather.hpp"
#include "engine/scene/skin_rain.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstring>

using namespace fv::render;
using fv::scene::Ground;
using fv::scene::Surroundings;

namespace {
fv::scene::Bounds boxOf(glm::vec3 lo, glm::vec3 hi) {
  fv::scene::Bounds b;
  b.add(lo);
  b.add(hi);
  return b;
}
}  // namespace

TEST(Weather, ClearAirAndADryFloorAreNoWeather) {
  const shaderio::PathWeather w =
      pathWeather(Surroundings{}, {.bounds = boxOf(glm::vec3(-1, 0, -1), glm::vec3(1, 2, 1)), .hasScene = true});
  EXPECT_FALSE(hasWeather(w));
  EXPECT_EQ(w.hazeExtinction, 0.0f);
}

TEST(Weather, TheHazeFillsASphereRoundTheSceneItsLampsAndTheEye) {
  Surroundings s;
  s.haze                      = {.on = true, .visibilityM = 50.0f, .glow = 0.7f, .heightM = 2.0f, .patches = 0.4f};
  const glm::vec3     lamps[] = {glm::vec3(0.0f, 1.0f, 6.0f)};
  const WeatherInputs in{
      .bounds = boxOf(glm::vec3(-1, 0, -1), glm::vec3(1, 2, 1)), .hasScene = true, .eye = glm::vec3(0, 1.6f, 3.0f), .lamps = lamps};
  const shaderio::PathWeather w = pathWeather(s, in);
  ASSERT_TRUE(hasWeather(w));
  EXPECT_NEAR(std::exp(-w.hazeExtinction * 50.0f), 0.02f, 1e-5f);
  const glm::vec3 centre(w.hazeSphere);
  EXPECT_EQ(centre, glm::vec3(0, 1, 0));
  EXPECT_GT(w.hazeSphere.w, glm::distance(lamps[0], centre));  // the lamp's beam is in it
  EXPECT_GT(w.hazeSphere.w, glm::distance(in.eye, centre));    // and the eye, strictly
  EXPECT_FLOAT_EQ(w.hazeInvHeight, 0.5f);
  EXPECT_FLOAT_EQ(w.hazeFloor, 0.0f);  // the floor's
  // over a body of water, the floor its surface
  s.ground.mode   = Ground::Mode::Water;
  s.ground.depthM = 0.4f;
  EXPECT_FLOAT_EQ(pathWeather(s, in).hazeFloor, 0.4f);
}

TEST(Weather, TheGroundsWaterGoesByItsMode) {
  Surroundings s;
  s.ground.wet = 0.7f;
  const WeatherInputs   in{.bounds = boxOf(glm::vec3(-1, 0.25f, -1), glm::vec3(1, 2, 1)), .hasScene = true};
  shaderio::PathWeather floor = pathWeather(s, in);
  EXPECT_FLOAT_EQ(floor.groundWet, 0.7f);
  EXPECT_EQ(floor.flags, 0u);
  s.ground.mode                     = Ground::Mode::Water;
  const shaderio::PathWeather water = pathWeather(s, in);
  EXPECT_EQ(water.groundWet, 0.0f);  // a floor under water isn't wet as a floor is
  EXPECT_FLOAT_EQ(water.waterDepth, Ground::kDefaultDepthM);
  EXPECT_NE(water.flags & shaderio::kWeatherWater, 0u);
  s.ground.mode                       = Ground::Mode::Catcher;
  const shaderio::PathWeather catcher = pathWeather(s, in);
  EXPECT_NE(catcher.flags & shaderio::kWeatherCatcher, 0u);
  EXPECT_EQ(catcher.groundWet, 0.0f);                  // no surface to wet
  EXPECT_NEAR(catcher.catcherStrength, 0.84f, 1e-6f);  // the old renderer's at its darkness of 0.6
  s.ground.mode = Ground::Mode::Off;
  EXPECT_FALSE(hasWeather(pathWeather(s, in)));
}

TEST(Weather, TheRainWetsAsItsRateSays) {
  Surroundings s;
  s.rain = {.on = true, .rateMmH = 10.0f};
  const shaderio::PathWeather w = pathWeather(s, {.rain = {.time = 4.0f, .shear = glm::vec2(-0.4f, 0.0f), .shelter = 1234}});
  EXPECT_FLOAT_EQ(w.rainRate, 10.0f);
  EXPECT_FLOAT_EQ(w.rainPuddles, 1.0f);
  EXPECT_NEAR(w.rainWet, 1.0f - std::exp(-10.0f), 1e-6f);
  EXPECT_EQ(w.rainShelter, 1234u);
  s.rain.on = false;
  EXPECT_EQ(pathWeather(s, {}).rainRate, 0.0f);
}

TEST(Weather, TheSkinsWaterIsPackedAsTheShaderReadsIt) {
  fv::scene::WaterLayer layer{.damp = 0.3f};
  layer.items.push_back(
      {.a = {0.5f, 0.5f}, .b = {0.5f, 0.5f}, .toTangent = {0.1f, 0.0f, 0.0f, 0.1f}, .radius = 1e-3f, .height = 5e-4f});
  const std::pair<uint32_t, const fv::scene::WaterLayer*> placed[] = {{1u, &layer}};
  fv::scene::WaterTables                                  tables   = fv::scene::packWater(3, placed);
  tables.grids[2].flags                                            = fv::scene::WaterTables::kKeepsDry;
  const PackedWater packed                                         = packedWater(tables);
  ASSERT_EQ(packed.grids, 3u);
  EXPECT_EQ(packed.cells % 16, 0u);
  EXPECT_EQ(packed.items % 16, 0u);
  EXPECT_GE(packed.bytes.size(), packed.items + sizeof(shaderio::WaterItem));
  shaderio::WaterGrid grid{};
  std::memcpy(&grid, packed.bytes.data() + sizeof(shaderio::WaterGrid), sizeof(grid));
  EXPECT_FLOAT_EQ(grid.damp, 0.3f);
  EXPECT_EQ(grid.width, tables.grids[1].width);
  std::memcpy(&grid, packed.bytes.data() + 2 * sizeof(shaderio::WaterGrid), sizeof(grid));
  EXPECT_EQ(grid.flags, shaderio::kWaterKeepsDry);
  shaderio::WaterItem item{};
  std::memcpy(&item, packed.bytes.data() + packed.items, sizeof(item));
  EXPECT_FLOAT_EQ(item.radius, 1e-3f);
  EXPECT_FLOAT_EQ(item.toTangent.x, 0.1f);
}

TEST(Weather, LandRoundTheSceneTakesTheFloorsPlaceWithItsWater) {
  // a planet's or a meadow's ground in the floor's place: no wet floor, body of water or catcher there (its
  // own water is the planet's), and the haze's floor is the scene's lowest point
  Surroundings s;
  s.ground.mode   = Ground::Mode::Water;
  s.ground.depthM = 0.5f;
  s.haze.on       = true;
  const WeatherInputs land{.bounds = boxOf(glm::vec3(-1, 0.25f, -1), glm::vec3(1, 2, 1)), .hasScene = true, .floor = false};
  shaderio::PathWeather w = pathWeather(s, land);
  EXPECT_EQ(w.flags & shaderio::kWeatherWater, 0u);
  EXPECT_EQ(w.waterDepth, 0.0f);
  EXPECT_FLOAT_EQ(w.hazeFloor, 0.25f);
  s.ground.mode = Ground::Mode::Catcher;
  EXPECT_EQ(pathWeather(s, land).flags & shaderio::kWeatherCatcher, 0u);
  s.ground.mode = Ground::Mode::Floor;
  s.ground.wet  = 1.0f;
  EXPECT_EQ(pathWeather(s, land).groundWet, 0.0f);
  WeatherInputs floor = land;
  floor.floor         = true;
  EXPECT_EQ(pathWeather(s, floor).groundWet, 1.0f);
}
