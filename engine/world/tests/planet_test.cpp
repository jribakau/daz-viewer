// A backdrop's planet as the World tab asks for it (world/planet.hpp): the planet files in their folder,
// one read and its numbers taken over a backdrop's, how far round the figures it is level, and what Go to
// lists and where it goes.

#include "engine/world/planet.hpp"

#include "engine/world/chart.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace W = fv::world;

std::filesystem::path folderOf(const std::string& name) {
  const std::filesystem::path folder = std::filesystem::path(testing::TempDir()) / "fv_planet" / name;
  std::filesystem::remove_all(folder);
  std::filesystem::create_directories(folder);
  return folder;
}

void writeFile(const std::filesystem::path& path, const std::string& text) {
  std::ofstream(path, std::ios::binary) << text;
}

// resources/planets/home.json's land and its places, on a smaller planet so it is quick to make
constexpr char kHome[] = R"({
  "name": "Home", "seed": 11, "radius": 20, "sea": 0.65, "relief": 1.0, "wild": 0.3, "site": [30, 14],
  "features": [
    { "kind": "land", "name": "the mainland", "at": [12, 0], "width": 19, "amount": 2.2 },
    { "kind": "range", "name": "the spine", "from": [38, -12], "to": [-8, 18], "width": 3, "amount": 1.0 },
    { "kind": "plain", "name": "the home plain", "at": [30, 14], "width": 3, "amount": 0.9 }
  ],
  "places": [
    { "kind": "region", "name": "the home farmland", "at": [30, 14], "width": 3, "amount": 2.5, "kinds": { "farm": 3 } },
    { "kind": "region", "name": "The Spine", "from": [38, -12], "to": [-8, 18], "width": 2, "amount": 0.15 },
    { "kind": "place", "name": "Hollin", "at": [31, 15.5], "place": "hamlet" }
  ]
})";

}  // namespace

TEST(WorldPlanet, ThePlanetFilesAreListedByTheirNames) {
  const std::filesystem::path folder = folderOf("names");
  writeFile(folder / "home.json", kHome);
  writeFile(folder / "zed.json", R"({"name": "a Moon"})");
  writeFile(folder / "broken.json", "{ not json");
  writeFile(folder / "not a name.json", R"({"name": "Spaced"})");
  writeFile(folder / "notes.txt", "not a planet");
  const std::vector<W::PlanetName> names = W::planetNames(folder);
  ASSERT_EQ(names.size(), 2u);
  EXPECT_EQ(names[0], (W::PlanetName{.id = "zed", .name = "a Moon"})) << "by name, case aside";
  EXPECT_EQ(names[1], (W::PlanetName{.id = "home", .name = "Home"}));
  EXPECT_TRUE(W::planetNames(folder / "none").empty());
}

TEST(WorldPlanet, AFileIsReadAndItsNumbersAreTheBackdrops) {
  const std::filesystem::path folder = folderOf("read");
  writeFile(folder / "home.json", kHome);
  writeFile(folder / "broken.json", R"({"radius": "big"})");
  const auto home = W::readPlanetFile(folder, "home");
  ASSERT_TRUE(home) << home.error();
  EXPECT_EQ(home->name, "Home");
  ASSERT_TRUE(home->features.site);
  EXPECT_EQ(home->settlement.named.size(), 1u);
  EXPECT_NE(W::readPlanetFile(folder, "nowhere").error().find("no planet is called nowhere"), std::string::npos);
  EXPECT_NE(W::readPlanetFile(folder, "broken").error().find("radius"), std::string::npos);
  EXPECT_FALSE(W::readPlanetFile(folder, "../home"));

  fv::scene::Backdrop b;
  b.kind                        = fv::scene::Backdrop::Kind::Planet;
  b.planet                      = "home";
  const fv::scene::Backdrop own = W::withFile(b, *home);
  EXPECT_EQ(own.seed, 11);
  EXPECT_EQ(own.radiusKm, 20.0);
  EXPECT_EQ(own.sea, 0.65);
  EXPECT_EQ(own.waves, b.waves) << "what the file doesn't say stays";
  const W::Spec spec = W::planetSpec(own, std::make_shared<const W::Features>(home->features), 5.0);
  EXPECT_EQ(spec.radius, 20000.0);
  EXPECT_EQ(spec.seed, 11);
  ASSERT_TRUE(spec.features);
}

TEST(WorldPlanet, ItIsLevelAFewMetresPastWhatStandsInTheScene) {
  EXPECT_EQ(W::levelFor(std::nullopt), W::kClearing);
  EXPECT_EQ(W::levelFor(0.5), 10.0);
  EXPECT_EQ(W::levelFor(6.0), 10.0);
  EXPECT_EQ(W::levelFor(7.0), 20.0);
  EXPECT_EQ(W::levelFor(43.0), 50.0);
}

// What stands in the scene reaches as far as its furthest triangle over the floor, as the old renderer's
// Standing read it from the triangles as fed: not by its box's corners, nor what a skin poses, nor what is
// under the floor or high over it, nor the planet's own ground
TEST(WorldPlanet, WhatStandsReachesAsFarAsItsTrianglesOverTheFloor) {
  using fv::scene::Placement;
  fv::scene::RenderScene scene;
  const auto             part = [&](std::vector<glm::vec3> positions, bool posed = false) {
    fv::scene::Vertices v;
    v.positions = std::move(positions);
    v.posed     = posed;
    std::vector<uint32_t> indices(v.positions.size());
    for(uint32_t i = 0; i < indices.size(); ++i)
      indices[i] = i;
    scene.vertices.push_back(std::move(v));
    scene.parts.push_back({.vertices = uint32_t(scene.vertices.size() - 1),
                           .indices  = fv::scene::SharedVector<uint32_t>(std::move(indices))});
    return uint32_t(scene.parts.size() - 1);
  };
  const auto at = [](glm::vec3 t) { return glm::translate(glm::mat4(1.0f), t); };
  // an L of two planks along x and along z, 10 m each: its box's corner is 14 m out, its triangles 10
  const uint32_t ell = part({{0, 1, 0}, {10, 1, 0}, {10, 1.1f, 0.1f}, {0, 1, 0}, {0, 1, 10}, {0.1f, 1.1f, 10}});
  scene.placements.push_back({.part = ell, .toWorld = at({0, 2, 0}), .prop = 1});
  EXPECT_NEAR(*W::standingReach(scene, 2.0, {}), std::hypot(10.0, 0.1), 1e-4);
  // high over the floor, under it, the planet's, a skin's: none further
  const uint32_t far = part({{40, 0, 0}, {41, 0, 0}, {40, 1, 0}});
  scene.placements.push_back({.part = far, .toWorld = at({0, 2.0f + 30.0f, 0}), .prop = 2});
  scene.placements.push_back({.part = far, .toWorld = at({0, -5, 0}), .prop = 3});
  scene.placements.push_back({.part = far, .toWorld = at({0, 2, 0}), .prop = 0});
  scene.placements.push_back({.part = part({{60, 2, 0}, {61, 2, 0}, {60, 3, 0}}, true), .prop = 4});
  scene.placements.push_back({.part = far, .toWorld = at({0, 2, 0}), .prop = 5, .modelPart = 7});
  const W::SkinnedPart skinned = [](uint32_t prop, uint32_t modelPart) { return prop == 5 && modelPart == 7; };
  EXPECT_NEAR(*W::standingReach(scene, 2.0, skinned), std::hypot(10.0, 0.1), 1e-4);
  // one reaching up into the band from under the floor stands there
  scene.placements.push_back({.part = part({{0, -1, 20}, {1, -1, 20}, {0, 0.5f, 20}}), .toWorld = at({0, 2, 0}), .prop = 6});
  EXPECT_NEAR(*W::standingReach(scene, 2.0, skinned), std::hypot(1.0, 20.0), 1e-4);
  EXPECT_EQ(W::levelFor(W::standingReach(scene, 2.0, skinned)), 30.0);
  EXPECT_FALSE(W::standingReach(fv::scene::RenderScene{}, 0.0, {})) << "nothing stands";
}

// Measuring what stands goes through every triangle of a rigid prop that could reach further: a million of
// them in tens of milliseconds, on the planet's second worker. Under a CPU cap it reads high.
TEST(WorldPlanet, WhatStandsIsMeasuredQuickly) {
  constexpr uint32_t    kSide = 708;  // 708 x 708 quads: a million triangles
  fv::scene::Vertices   v;
  std::vector<uint32_t> indices;
  for(uint32_t j = 0; j <= kSide; ++j)
    for(uint32_t i = 0; i <= kSide; ++i)
      v.positions.emplace_back(float(i) * 0.1f - 35.0f, 0.5f, float(j) * 0.1f - 35.0f);
  for(uint32_t j = 0; j < kSide; ++j)
    for(uint32_t i = 0; i < kSide; ++i) {
      const uint32_t a = j * (kSide + 1) + i;
      indices.insert(indices.end(), {a, a + 1, a + kSide + 1, a + 1, a + kSide + 2, a + kSide + 1});
    }
  fv::scene::RenderScene scene;
  scene.vertices.push_back(std::move(v));
  scene.parts.push_back({.vertices = 0, .indices = fv::scene::SharedVector<uint32_t>(std::move(indices))});
  scene.placements.push_back({.part = 0, .prop = 1});
  const auto                  started = std::chrono::steady_clock::now();
  const std::optional<double> reach   = W::standingReach(scene, 0.0, {});
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  std::printf("[ standing ] %zu triangles measured in %.1f ms\n", scene.parts[0].triangleCount(), ms);
  ASSERT_TRUE(reach);
  EXPECT_NEAR(*reach, std::hypot(35.8, 35.8), 1e-3);
  EXPECT_LT(ms, 2000.0);
}

TEST(WorldPlanet, GoToListsWhereTheFiguresStandWhatTheFileNamesAndTheNearestOfEachBiome) {
  const std::filesystem::path folder = folderOf("goto");
  writeFile(folder / "home.json", kHome);
  const auto file = W::readPlanetFile(folder, "home");
  ASSERT_TRUE(file);
  const fv::scene::Backdrop b =
      W::withFile(fv::scene::Backdrop{.kind = fv::scene::Backdrop::Kind::Planet, .planet = "home"}, *file);
  const W::World world = W::make(W::planetSpec(b, std::make_shared<const W::Features>(file->features), 5.0), {.map = 128});
  const std::vector<W::Spot> spots = W::goToSpots(world, &file->settlement);
  ASSERT_GE(spots.size(), 4u);
  EXPECT_EQ(spots[0].kind, "home");
  EXPECT_EQ(spots[0].distance, 0.0);
  EXPECT_EQ(W::spotLabel(spots[0]), "Where the figures stand");
  // the file's names, a name once whatever its case (a region and a range both "the spine"), nearest first
  int    spines = 0;
  double last   = 0.0;
  bool   ground = false;
  for(size_t i = 1; i < spots.size(); i++) {
    const W::Spot& s = spots[i];
    spines += s.name == "the spine" || s.name == "The Spine" ? 1 : 0;
    if(s.kind == "ground") {
      ground = true;
      continue;
    }
    EXPECT_FALSE(ground) << "the file's names before the grounds";
    EXPECT_GE(s.distance, last);
    last = s.distance;
  }
  EXPECT_EQ(spines, 1);
  EXPECT_TRUE(ground);
  EXPECT_TRUE(std::ranges::any_of(spots, [](const W::Spot& s) { return s.name == "Hollin" && s.kind == "place"; }));
  // a place's label says how far it is
  EXPECT_EQ(W::spotLabel({.name = "hollin", .kind = "place", .distance = 1234.0}), "Hollin · 1.2 km");
  EXPECT_EQ(W::spotLabel({.name = "x", .kind = "ground", .distance = 12345.0}), "X · 12 km");
  EXPECT_EQ(W::spotLabel({.name = "x", .kind = "ground", .distance = 345.4}), "X · 345 m");

  // home: the figures from a few metres off; elsewhere over the place, looking north and down
  const W::View home = W::goToView(world, spots[0]);
  EXPECT_EQ(home.eye, W::kHomeEye);
  const W::Spot&   there = spots.back();
  const W::View    view  = W::goToView(world, there);
  const glm::dvec3 d     = W::directionOf(there.at.x, there.at.y);
  EXPECT_NEAR(glm::length(W::toPlanet(world, view.eye) - d), 0.0, 1e-6) << "over the place";
  EXPECT_GT(W::heightOver(world, view.eye), 0.5 * W::kGoToOver);
  EXPECT_GT(glm::dot(view.up, W::toScene(world, d, 0.0) - world.frame.centre), 0.0) << "the planet's up there";
}

TEST(WorldPlanet, ALatitudeAndLongitudeAreWrittenAsAPlanetFileWritesThem) {
  EXPECT_EQ(W::formatLatLon({30.0, 14.0}, 0.5), "[30.0, 14.0]");
  EXPECT_EQ(W::formatLatLon({30.123456, -190.0}, 0.001), "[30.123, 170.000]");
  EXPECT_EQ(W::formatLatLon({-5.5, 5.5}, 1e-9), "[-5.5000, 5.5000]");
}
