// The physical sky's keys of a scene file's `lighting`, read and written as the old app did
#include "engine/io/scene_file.hpp"
#include "engine/scene/sun_path.hpp"

#include <gtest/gtest.h>
#include <json.hpp>

#include <filesystem>
#include <fstream>
#include <string>

using fv::io::readSceneFile;
using fv::scene::Clouds;
using fv::scene::Environment;
using fv::scene::Season;
using fv::scene::Sky;
using fv::scene::Surroundings;
using Json = nlohmann::ordered_json;

namespace {

std::filesystem::path writeFile(const std::string& name, const std::string& text) {
  const std::filesystem::path folder = std::filesystem::path(testing::TempDir()) / "fv_scene_sky";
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

// samples/0TEST.fvscene's lighting: a low sun at sunset under a breaking deck of stratus
constexpr char kStratusDusk[] = R"({"version": 2, "lighting": {"envSource": "sky", "envIntensity": 1,
  "sunEnabled": true, "sunIntensity": 2.2, "sunAzimuth": 72.30000000000001, "sunElevation": 2.1,
  "sunTime": 19.476880735097488, "sunSeason": "summer", "exposureFollowsSun": false, "cloudCoverage": 0.59,
  "cloudThickness": 0.4, "cloudSeed": 0, "cloudType": "stratus", "cloudMidCoverage": 0, "cloudHighCoverage": 0}})";

}  // namespace

TEST(SceneSky, ReadsTheSkyAsTheOldAppOpenedIt) {
  const Surroundings s = read("stratus.fvscene", kStratusDusk);
  EXPECT_EQ(s.environment.source, Environment::Source::Sky);
  EXPECT_EQ(s.sky.clouds.kind, Clouds::Kind::Stratus);
  EXPECT_FLOAT_EQ(s.sky.clouds.coverage, 0.59f);
  EXPECT_FLOAT_EQ(s.sky.clouds.thicknessKm, 0.4f);
  EXPECT_EQ(s.sky.season, Season::Summer);
  EXPECT_FALSE(s.sky.exposureFollowsSun);
  // the clock follows the sun's height: the file's hour, or the one that height comes at
  ASSERT_TRUE(s.sky.hour);
  EXPECT_NEAR(fv::scene::sunAt(*s.sky.hour, Season::Summer).elevation, 2.1, 1e-3);
  EXPECT_NEAR(*s.sky.hour, 19.477, 0.01);
  // what it doesn't say of the moon and the night stays as it was (the old app's open)
  Surroundings before;
  before.sky.moon         = false;
  before.sky.moonPhase    = 0.25f;
  const Surroundings kept = read("stratus kept.fvscene", kStratusDusk, before);
  EXPECT_FALSE(kept.sky.moon);
  EXPECT_EQ(kept.sky.moonPhase, 0.25f);
}

TEST(SceneSky, AFileFromBeforeTheCloudsHasAClearSkyAndItsOwnAir) {
  Surroundings before;
  before.sky.clouds.coverage    = 0.8f;
  before.sky.visibilityKm       = 5.0f;
  before.sky.exposureFollowsSun = true;
  const Surroundings s          = read("old.fvscene", R"({"version": 2, "lighting": {"envSource": "sky",
    "sunElevation": 30, "sunAzimuth": 10}})",
                                       before);
  EXPECT_EQ(s.sky.clouds, Clouds{});
  EXPECT_EQ(s.sky.visibilityKm, 0.0f);
  EXPECT_FALSE(s.sky.exposureFollowsSun);
  // a sun placed by hand gets the afternoon hour its height comes at
  ASSERT_TRUE(s.sky.hour);
  EXPECT_GT(*s.sky.hour, 12.0f);
  // and one of the single tier there was: its altocumulus the mid tier's now
  const Surroundings alto = read("alto.fvscene", R"({"version": 2, "lighting": {"envSource": "sky",
    "cloudType": "altocumulus", "cloudCoverage": 0.4, "cloudThickness": 3}})");
  EXPECT_EQ(alto.sky.clouds.coverage, 0.0f);
  EXPECT_FLOAT_EQ(alto.sky.clouds.mid, 0.4f);
  EXPECT_EQ(alto.sky.clouds.kind, Clouds::Kind::Cumulus);
  EXPECT_FLOAT_EQ(alto.sky.clouds.thicknessKm, Clouds::kCumulusKm);
}

TEST(SceneSky, ValuesTheOldAppWouldntTakeAreLeftOut) {
  const Surroundings s = read("wild.fvscene", R"({"version": 3, "lighting": {"envSource": "sky",
    "skyVisibility": 900, "sunTime": "noon", "sunSeason": "monsoon", "moonEnabled": 1, "moonPhase": 2,
    "cloudCoverage": 1.5, "cloudThickness": 9, "cloudSeed": -3, "cloudType": "nimbus", "cloudDrift": 500}})");
  EXPECT_EQ(s.sky.visibilityKm, 0.0f);
  EXPECT_EQ(s.sky.season, Season::Summer);
  EXPECT_TRUE(s.sky.moon);
  EXPECT_EQ(s.sky.moonPhase, Sky::kFullMoon);
  EXPECT_EQ(s.sky.clouds, Clouds{});
}

TEST(SceneSky, TheSkyIsWrittenAsTheOldAppWroteItAndReadBack) {
  Surroundings s;
  s.environment.source             = Environment::Source::Sky;
  s.sun.azimuthDeg                 = -47.2f;
  s.sun.elevationDeg               = float(fv::scene::sunAt(9.5, Season::Winter).elevation);
  s.sky                            = Sky{.visibilityKm       = 12.0f,
                                         .hour               = 9.5f,
                                         .season             = Season::Winter,
                                         .moon               = false,
                                         .moonPhase          = 0.75f,
                                         .night              = false,
                                         .exposureFollowsSun = true,
                                         .clouds             = {.coverage     = 0.5f,
                                                                .thicknessKm  = Clouds::kStratocumulusKm,
                                                                .kind         = Clouds::Kind::Stratocumulus,
                                                                .mid          = 0.2f,
                                                                .high         = 0.3f,
                                                                .seed         = 5,
                                                                .driftKmh     = 30.0f,
                                                                .driftFromDeg = -45.0f}};
  const std::filesystem::path path = writeFile("written.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, {.stage = {.surroundings = s}}));
  const Json lighting = jsonOf(path).at("lighting");
  EXPECT_EQ(lighting.at("envSource"), "sky");
  EXPECT_EQ(lighting.at("sunSeason"), "winter");
  EXPECT_EQ(lighting.at("sunTime"), 9.5);
  EXPECT_EQ(lighting.at("cloudType"), "stratocumulus");
  EXPECT_EQ(lighting.at("cloudSeed"), 5);
  EXPECT_EQ(lighting.at("moonEnabled"), false);
  EXPECT_EQ(lighting.at("exposureFollowsSun"), true);
  EXPECT_EQ(lighting.at("skyVisibility"), 12);
  const Surroundings again = read("written again.fvscene", lighting.dump().insert(0, R"({"version": 3, "lighting": )") + "}");
  EXPECT_EQ(again.sky, s.sky);
  EXPECT_EQ(again.environment.source, Environment::Source::Sky);

  // a sun placed by hand has no hour: null, as the old app wrote it
  s.sky.hour         = std::nullopt;
  s.sun.elevationDeg = 85.0f;  // higher than a winter's sun gets
  ASSERT_TRUE(fv::io::writeSceneFile(path, {.stage = {.surroundings = s}}));
  EXPECT_TRUE(jsonOf(path).at("lighting").at("sunTime").is_null());
  EXPECT_FALSE(readSceneFile(path).surroundings.empty());
}

TEST(SceneSky, ASaveWritesOnlyWhatChangedOfTheSky) {
  const fv::io::SceneFile file = readSceneFile(writeFile("dusk.fvscene", kStratusDusk));
  ASSERT_TRUE(file.ok()) << file.error;
  Surroundings was;
  file.surroundings.applyTo(was);
  Surroundings now                 = was;
  now.sky.clouds.coverage          = 0.25f;
  const std::filesystem::path path = writeFile("dusk again.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, {.original = file.json, .stage = {.surroundings = now}, .wasSurroundings = was}));
  const Json before = Json::parse(kStratusDusk).at("lighting"), after = jsonOf(path).at("lighting");
  EXPECT_EQ(after.at("cloudCoverage"), 0.25);
  // the rest as the file had it: no key it didn't have, none of its changed
  for(const auto& [key, value] : before.items())
    if(key != "cloudCoverage")
      EXPECT_EQ(after.at(key), value) << key;
  EXPECT_FALSE(after.contains("moonEnabled"));
  EXPECT_FALSE(after.contains("cloudDrift"));
}
