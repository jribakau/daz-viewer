// The weather's keys of a scene file (the haze and the rain in its `lighting`, the ground's water in its
// `raster`, a figure's rain on its skin), read and written as the old app did
#include "engine/io/scene_file.hpp"

#include <gtest/gtest.h>
#include <json.hpp>

#include <filesystem>
#include <fstream>
#include <string>

using fv::io::readSceneFile;
using fv::io::SceneProp;
using fv::scene::Ground;
using fv::scene::Haze;
using fv::scene::Rain;
using fv::scene::SkinRain;
using fv::scene::Surroundings;
using Json = nlohmann::ordered_json;

namespace {

std::filesystem::path writeFile(const std::string& name, const std::string& text) {
  const std::filesystem::path folder = std::filesystem::path(testing::TempDir()) / "fv_scene_weather";
  std::filesystem::create_directories(folder);
  std::ofstream(folder / name, std::ios::binary) << text;
  return folder / name;
}

Json jsonOf(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return Json::parse(in);
}

Surroundings read(const std::string& name, const std::string& text, Surroundings from = {}) {
  const fv::io::SceneFile file = readSceneFile(writeFile(name, text));
  EXPECT_TRUE(file.ok()) << file.error;
  file.surroundings.applyTo(from);
  return from;
}

// samples/00.fvscene's weather: no haze, the rain off but set, the floor under half a metre of water
constexpr char kStill[] = R"({"version": 3, "app": "Figure Viewer", "props": [],
  "lighting": {"envSource": "sky", "hazeEnabled": false, "hazeVisibility": 100, "hazeGlow": 0.7, "hazeHeight": 0,
               "hazePatches": 0, "rainEnabled": false, "rainRate": 5, "rainWind": 1.5, "rainFalling": false},
  "raster": {"ground": "water", "groundWater": 0, "groundRipples": 0.25, "groundDepth": 0.5, "groundWaves": 0.4}})";

}  // namespace

TEST(SceneWeather, ReadsTheHazeTheRainAndTheWaterAsTheOldAppOpenedThem) {
  const Surroundings s = read("still.fvscene", kStill);
  EXPECT_FALSE(s.haze.on);
  EXPECT_FALSE(s.rain.on);
  EXPECT_FLOAT_EQ(s.rain.windMs, 1.5f);
  EXPECT_FALSE(s.rain.falling);
  EXPECT_EQ(s.ground.mode, Ground::Mode::Water);
  EXPECT_FLOAT_EQ(s.ground.depthM, 0.5f);
  EXPECT_FLOAT_EQ(s.ground.waves, 0.4f);

  const Surroundings hazy = read("hazy.fvscene", R"({"version": 3, "lighting": {"hazeEnabled": true, "hazeVisibility": 20,
    "hazeGlow": 0.5, "hazeHeight": 2.5, "hazePatches": 0.75, "rainEnabled": true, "rainRate": 50, "rainWind": 6},
    "raster": {"ground": "floor", "groundWater": 0.6, "groundRipples": 0.1}})");
  EXPECT_EQ(hazy.haze, (Haze{.on = true, .visibilityM = 20.0f, .glow = 0.5f, .heightM = 2.5f, .patches = 0.75f}));
  EXPECT_TRUE(hazy.rain.on);
  EXPECT_FLOAT_EQ(hazy.rain.rateMmH, 50.0f);
  EXPECT_FLOAT_EQ(hazy.rain.windMs, 6.0f);
  EXPECT_TRUE(hazy.rain.falling);  // as it was: the file doesn't say
  EXPECT_FLOAT_EQ(hazy.ground.wet, 0.6f);
  EXPECT_FLOAT_EQ(hazy.ground.ripples, 0.1f);
}

TEST(SceneWeather, AFileFromBeforeTheHazeHasClearAirAndKeepsTheRain) {
  Surroundings before;
  before.haze          = {.on = true, .visibilityM = 10.0f, .glow = 0.2f, .heightM = 3.0f, .patches = 1.0f};
  before.rain          = {.on = true, .rateMmH = 20.0f, .windMs = 4.0f, .falling = false};
  before.ground.wet    = 0.8f;
  before.ground.depthM = 2.0f;
  const Surroundings s =
      read("old.fvscene", R"({"version": 2, "lighting": {"envSource": "studio"}, "raster": {"ground": "floor"}})", before);
  EXPECT_EQ(s.haze, Haze{});
  EXPECT_EQ(s.rain, before.rain);  // the old app's open left the rain alone
  EXPECT_EQ(s.ground.wet, 0.0f);   // dry, the water's defaults
  EXPECT_EQ(s.ground.depthM, Ground::kDefaultDepthM);
}

TEST(SceneWeather, ValuesTheOldAppWouldntTakeAreLeftOut) {
  const Surroundings s = read("wild.fvscene", R"({"version": 3, "lighting": {"hazeEnabled": "yes", "hazeVisibility": 0.5,
    "hazeGlow": 2, "hazeHeight": -1, "hazePatches": 9, "rainEnabled": 1, "rainRate": -5, "rainWind": 99},
    "raster": {"ground": "floor", "groundWater": 3, "groundDepth": 50, "groundWaves": -1}})");
  EXPECT_EQ(s.haze, Haze{});
  EXPECT_EQ(s.rain, Rain{});
  EXPECT_EQ(s.ground.wet, 0.0f);
  EXPECT_EQ(s.ground.depthM, Ground::kDefaultDepthM);
  EXPECT_EQ(s.ground.waves, Ground::kDefaultWaves);
}

TEST(SceneWeather, TheWeatherIsWrittenAsTheOldAppWroteItAndReadBack) {
  Surroundings s;
  s.haze   = {.on = true, .visibilityM = 45.0f, .glow = 0.6f, .heightM = 1.5f, .patches = 0.4f};
  s.rain   = {.on = true, .rateMmH = 2.5f, .windMs = 3.5f, .falling = false};
  s.ground = {.mode = Ground::Mode::Water, .wet = 0.45f, .ripples = 0.7f, .depthM = 1.2f, .waves = 0.9f};
  const std::filesystem::path path = writeFile("written.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, {.stage = {.surroundings = s}}));
  const Json file = jsonOf(path);
  EXPECT_EQ(file.at("lighting").at("hazeEnabled"), true);
  EXPECT_EQ(file.at("lighting").at("hazeVisibility"), 45);
  EXPECT_EQ(file.at("lighting").at("rainRate"), 2.5);
  EXPECT_EQ(file.at("lighting").at("rainFalling"), false);
  EXPECT_EQ(file.at("raster").at("ground"), "water");
  EXPECT_EQ(file.at("raster").at("groundDepth"), 1.2);
  const Surroundings again = read("written again.fvscene", file.dump());
  EXPECT_EQ(again.haze, s.haze);
  EXPECT_EQ(again.rain, s.rain);
  EXPECT_EQ(again.ground.mode, Ground::Mode::Water);
  EXPECT_EQ(again.ground.wet, s.ground.wet);
  EXPECT_EQ(again.ground.ripples, s.ground.ripples);
  EXPECT_EQ(again.ground.depthM, s.ground.depthM);
  EXPECT_EQ(again.ground.waves, s.ground.waves);
}

TEST(SceneWeather, ASaveWritesOnlyWhatChangedOfTheWeather) {
  const fv::io::SceneFile file = readSceneFile(writeFile("still again.fvscene", kStill));
  ASSERT_TRUE(file.ok()) << file.error;
  Surroundings was;
  file.surroundings.applyTo(was);
  Surroundings now                 = was;
  now.rain.on                      = true;
  now.ground.waves                 = 0.8f;
  const std::filesystem::path path = writeFile("still saved.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, {.original = file.json, .stage = {.surroundings = now}, .wasSurroundings = was}));
  const Json before = Json::parse(kStill), after = jsonOf(path);
  EXPECT_EQ(after.at("lighting").at("rainEnabled"), true);
  EXPECT_EQ(after.at("raster").at("groundWaves"), 0.8);
  for(const char* key : {"hazeEnabled", "hazeVisibility", "rainRate", "rainWind", "rainFalling"})
    EXPECT_EQ(after.at("lighting").at(key), before.at("lighting").at(key)) << key;
  for(const char* key : {"ground", "groundWater", "groundRipples", "groundDepth"})
    EXPECT_EQ(after.at("raster").at(key), before.at("raster").at(key)) << key;
}

TEST(SceneWeather, AFiguresRainOnItsSkinRoundTrips) {
  // samples/1TEST.fvscene's: the old renderer's record, every key
  const fv::io::SceneFile file = readSceneFile(writeFile("wet.fvscene", R"({"version": 3, "app": "Figure Viewer", "props": [
    {"id": "p:1", "kind": "character", "name": "Leyla", "parent": null, "visible": true,
     "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "s": [1, 1, 1]},
     "source": {"path": null, "rel": "People/Genesis 9/Leyla.duf", "format": "duf"},
     "figure": {"worn": [], "morphs": {}, "pose": [], "materials": {}, "materialPresets": [],
                "rain": {"on": true, "amount": 0.6000000238418579, "time": 30, "dried": 5, "seed": 7}, "dforce": false}},
    {"id": "p:2", "kind": "character", "name": "Dry", "parent": null, "visible": true,
     "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "s": [1, 1, 1]},
     "source": {"path": null, "rel": "People/Genesis 9/Dry.duf", "format": "duf"},
     "figure": {"rain": {"amount": 0.5}}},
    {"id": "p:3", "kind": "character", "name": "Wild", "parent": null, "visible": true,
     "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "s": [1, 1, 1]},
     "source": {"path": null, "rel": "People/Genesis 9/Wild.duf", "format": "duf"},
     "figure": {"rain": {"on": false, "amount": 9, "time": "long", "dried": -3, "seed": 2.5}}}]})"));
  ASSERT_TRUE(file.ok()) << file.error;
  ASSERT_EQ(file.props.size(), 3u);
  ASSERT_TRUE(file.props[0].rain);
  EXPECT_TRUE(file.props[0].rain->on);
  EXPECT_FLOAT_EQ(file.props[0].rain->amount, 0.6f);
  EXPECT_FLOAT_EQ(file.props[0].rain->driedS, 5.0f);
  EXPECT_EQ(file.props[0].rain->seed, 7u);
  EXPECT_FALSE(file.props[1].rain);  // a block without its switch is dropped
  ASSERT_TRUE(file.props[2].rain);   // held to its ranges, what isn't a value its default
  EXPECT_EQ(file.props[2].rain->amount, SkinRain::kMostAmount);
  EXPECT_EQ(file.props[2].rain->timeS, SkinRain::kDefaultTimeS);
  EXPECT_EQ(file.props[2].rain->driedS, 0.0f);
  EXPECT_EQ(file.props[2].rain->seed, 1u);

  // a save writes the changed one's whole, over what else its record has; the other's as it was
  std::vector<SceneProp> props     = file.props;
  props[0].rain                    = SkinRain{.on = true, .amount = 0.25f, .timeS = 60.0f, .driedS = 0.0f, .seed = 8};
  props[0].writesRain              = true;
  const std::filesystem::path path = writeFile("wet saved.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, {.original = file.json, .props = props}));
  const Json after = jsonOf(path);
  EXPECT_EQ(after.at("props")[0].at("figure").at("rain"),
            Json::parse(R"({"on": true, "amount": 0.25, "time": 60, "dried": 0, "seed": 8})"));
  EXPECT_EQ(after.at("props")[0].at("figure").at("dforce"), false);
  EXPECT_EQ(after.at("props")[2].at("figure").at("rain").at("time"), "long");  // not written: as it was
  const fv::io::SceneFile again = readSceneFile(path);
  ASSERT_TRUE(again.ok()) << again.error;
  EXPECT_EQ(again.props[0].rain, props[0].rain);

  // one whose rain went written as none: its record's goes, what else it has kept; it opens dry
  props[0].rain       = std::nullopt;
  props[2].writesRain = false;
  ASSERT_TRUE(fv::io::writeSceneFile(path, {.original = again.json, .props = props}));
  const Json dried = jsonOf(path);
  EXPECT_FALSE(dried.at("props")[0].at("figure").contains("rain"));
  EXPECT_EQ(dried.at("props")[0].at("figure").at("dforce"), false);
  EXPECT_EQ(dried.at("props")[2].at("figure").at("rain").at("time"), "long");
  const fv::io::SceneFile reopened = readSceneFile(path);
  ASSERT_TRUE(reopened.ok()) << reopened.error;
  EXPECT_FALSE(reopened.props[0].rain);
}
