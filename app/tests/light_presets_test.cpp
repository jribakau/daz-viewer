#include "app/light_presets.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <fstream>

using fv::app::findSampleImages;
using fv::app::LightPreset;
using fv::app::lightPresets;
using fv::scene::Environment;
using fv::scene::Ground;
using fv::scene::Surroundings;

namespace {
// A folder of samples (samples/hdri) under a repository of a build, with the presets' HDRIs in it
// when `withImages`
std::filesystem::path sampleImages(bool withImages) {
  const std::filesystem::path images =
      std::filesystem::path(testing::TempDir()) / "fv_presets" / (withImages ? "with" : "without") / "samples" / "hdri";
  std::filesystem::create_directories(images);
  if(withImages)
    for(const char* name : {"brown_photostudio_02_2k.hdr", "kloofendal_48d_partly_cloudy_puresky_2k.hdr"})
      std::ofstream(images / name) << "#?RADIANCE\n";
  return images;
}

const std::vector<LightPreset>& presets() {
  static const std::vector<LightPreset> all = lightPresets(sampleImages(true));
  return all;
}

const LightPreset& named(const char* label) {
  const auto found =
      std::ranges::find_if(presets(), [&](const LightPreset& p) { return p.label == QLatin1String(label); });
  EXPECT_NE(found, presets().end()) << label;
  return *found;
}
}  // namespace

TEST(LightPresets, TheStudioIsHowTheLightStartsAndEachIsInAGroup) {
  EXPECT_TRUE(named("Studio").lights(Surroundings{}));
  for(const LightPreset& preset : presets())
    EXPECT_TRUE(preset.group == "Outdoor" || preset.group == "Studio" || preset.group == "Checks") << preset.label.toStdString();
  // in the old app's order of them
  EXPECT_EQ(presets().front().group, "Outdoor");
  EXPECT_EQ(presets().back().group, "Checks");
}

TEST(LightPresets, TheUsersOwnAreKeptAndReadBackAndOneOfTheSameNameReplaced) {
  using fv::app::SavedLightPreset;
  SavedLightPreset mine{.name = "Evening", .environment = named("Overcast").environment, .sun = named("Rembrandt").sun};
  mine.environment.rotationDeg = 42.0f;
  const SavedLightPreset other{.name = "Night", .environment = named("Moonlight").environment, .sun = named("Moonlight").sun};
  const auto kept = fv::app::writeSavedPresets({mine, other});
  EXPECT_EQ(fv::app::readSavedPresets(kept), (std::vector{mine, other}));
  // one of the same name, in any case, goes in its place
  SavedLightPreset again = mine;
  again.name             = "evening";
  again.sun.on           = false;
  const auto replaced    = fv::app::withSaved({mine, other}, again);
  ASSERT_EQ(replaced.size(), 2u);
  EXPECT_FALSE(replaced[0].sun.on);
  EXPECT_EQ(fv::app::withSaved({mine}, other).size(), 2u);
  // what can't be read is left out
  EXPECT_TRUE(fv::app::readSavedPresets("not json").empty());
  EXPECT_EQ(fv::app::readSavedPresets(R"([{"name": " "}, {"name": "Bare"}])").size(), 1u);
  // and a saved one is put on as a preset is
  EXPECT_TRUE(mine.preset().lights(mine.preset().on({})));
}

TEST(LightPresets, OnePutOnIsTheOnlyOneThatLightsTheSceneAndTheGroundStays) {
  Surroundings before;
  before.ground.mode = Ground::Mode::Off;
  before.ground.fade = 7.0f;
  for(size_t i = 0; i < presets().size(); ++i) {
    const Surroundings after = presets()[i].on(before);
    EXPECT_EQ(after.ground, before.ground) << presets()[i].label.toStdString();
    for(size_t j = 0; j < presets().size(); ++j)
      EXPECT_EQ(presets()[j].lights(after), i == j)
          << presets()[i].label.toStdString() << " lit as " << presets()[j].label.toStdString();
  }
}

TEST(LightPresets, OneLightsTheSceneJudgedOnWhatShowsAsTheOldAppJudgedIt) {
  // a float's saving off, and the place of a sun that is off: still the photo studio
  Surroundings lit = named("Photo studio").on({});
  ASSERT_FALSE(lit.sun.on);
  lit.environment.intensity += 1e-4f;
  lit.sun.azimuthDeg = 120.0f;
  lit.sun.color      = glm::vec3(0.1f, 0.2f, 0.3f);
  EXPECT_TRUE(named("Photo studio").lights(lit));
  lit.environment.intensity += 0.1f;  // a step of its slider: not any more
  EXPECT_FALSE(named("Photo studio").lights(lit));
  // a built-in's HDRI by its file's name, wherever it lies and in any case
  Surroundings moved      = named("Overcast").on({});
  moved.environment.image = std::filesystem::path("D:/elsewhere/KLOOFENDAL_48d_partly_cloudy_puresky_2k.HDR");
  EXPECT_TRUE(named("Overcast").lights(moved));
  // a saved one's by its path
  const fv::app::SavedLightPreset mine{
      .name = "Mine", .environment = named("Overcast").environment, .sun = named("Overcast").sun};
  EXPECT_FALSE(mine.preset().lights(moved));
  EXPECT_TRUE(mine.preset().lights(named("Overcast").on({})));
  // the sun on: its place within a twentieth of a degree, round the turn
  Surroundings key = named("Rembrandt").on({});
  key.sun.azimuthDeg += 360.0f;
  EXPECT_TRUE(named("Rembrandt").lights(key));
  key.sun.azimuthDeg += 0.5f;
  EXPECT_FALSE(named("Rembrandt").lights(key));
  // a plain room's turn doesn't show
  Surroundings room            = named("White furnace").on({});
  room.environment.rotationDeg = 90.0f;
  EXPECT_TRUE(named("White furnace").lights(room));
}

TEST(LightPresets, TheSamplesHdrisAreFoundThreeFoldersDeepInAnyCase) {
  const std::filesystem::path samples = std::filesystem::path(testing::TempDir()) / "fv_samples_hdri" / "samples";
  std::filesystem::remove_all(samples);
  for(const auto& [folder, name] : std::vector<std::pair<std::filesystem::path, std::string>>{
          {"hdri", "sky.hdr"}, {"hdri/indoor", "STUDIO.HDR"}, {"a/b/c", "deep.hdr"}, {"a/b/c/d", "deeper.hdr"}, {"hdri", "notes.txt"}}) {
    std::filesystem::create_directories(samples / folder);
    std::ofstream(samples / folder / name) << "#?RADIANCE\n";
  }
  const std::vector<std::filesystem::path> found = fv::app::sampleImagesIn(samples);
  std::vector<std::string>                 names;
  for(const std::filesystem::path& path : found)
    names.push_back(path.filename().string());
  EXPECT_EQ(names, (std::vector<std::string>{"deep.hdr", "STUDIO.HDR", "sky.hdr"}));
  EXPECT_TRUE(fv::app::sampleImagesIn({}).empty());
}

TEST(LightPresets, EachSaysWhatItShows) {
  for(const LightPreset& preset : presets()) {
    EXPECT_FALSE(preset.label.isEmpty());
    EXPECT_FALSE(preset.tip.isEmpty()) << preset.label.toStdString();
  }
}

TEST(LightPresets, APortraitsKeyIsASoftboxAndTheFurnaceHasNoSun) {
  const float degrees = 2.0f * named("Rembrandt").sun.halfAngle() * 180.0f / glm::pi<float>();
  EXPECT_NEAR(degrees, 20.0f, 0.01f);
  EXPECT_FALSE(named("White furnace").sun.on);
}

TEST(LightPresets, AnHdrisIsOfferedOnlyWhenTheImageIsThere) {
  const Environment& overcast = named("Overcast").environment;
  EXPECT_EQ(overcast.source, Environment::Source::Image);
  EXPECT_TRUE(std::filesystem::is_regular_file(overcast.image));

  const auto without = lightPresets(sampleImages(false));
  EXPECT_EQ(without.size(), presets().size() - 2);
  EXPECT_TRUE(std::ranges::none_of(without, [](const LightPreset& p) {
    return p.environment.source == Environment::Source::Image;
  }));
}

TEST(LightPresets, OneWithoutAnImageKeepsTheImageLoadedToGoBackTo) {
  Surroundings       lit    = named("Overcast").on({});
  const Surroundings studio = named("Studio").on(lit);
  EXPECT_EQ(studio.environment.source, Environment::Source::Studio);
  EXPECT_EQ(studio.environment.image, lit.environment.image);
  EXPECT_TRUE(named("Studio").lights(studio));
}

TEST(LightPresets, TheSamplesImagesAreFoundFromABuildsFolder) {
  const std::filesystem::path images = sampleImages(true);
  const std::filesystem::path build  = images.parent_path().parent_path() / "build" / "bin" / "Release";
  std::filesystem::create_directories(build);
  EXPECT_EQ(findSampleImages(build), images);
  EXPECT_TRUE(findSampleImages(std::filesystem::path(testing::TempDir()) / "fv_presets").empty());
}

TEST(LightPresets, TheSkysOwnPutOnTheSunAtTheirStopOfTheDayAndKeepTheCamerasMetering) {
  const LightPreset& golden = named("Golden hour");
  EXPECT_EQ(golden.environment.source, Environment::Source::Sky);
  ASSERT_TRUE(golden.sky.hour);
  EXPECT_NEAR(golden.sun.elevationDeg, 6.0f, 1e-3f);  // the sun 6 degrees up in the evening
  EXPECT_EQ(golden.sun.azimuthDeg, 70.0f);
  EXPECT_FLOAT_EQ(named("Broken cloud").sky.clouds.coverage, 0.5f);
  EXPECT_FALSE(named("Open shade").sun.on);
  // put on, whether the exposure follows the sky stays the camera's
  Surroundings before;
  before.sky.exposureFollowsSun = false;
  before.sky.clouds.high        = 0.3f;
  const Surroundings after      = golden.on(before);
  EXPECT_FALSE(after.sky.exposureFollowsSun);
  EXPECT_EQ(after.sky.clouds.high, 0.0f);  // the rest of the sky the preset's
  EXPECT_TRUE(golden.lights(after));
  // the sky sets the sun's colour and size: they don't count under it, its clouds do
  Surroundings coloured = after;
  coloured.sun.color    = glm::vec3(1, 0, 0);
  coloured.sun.softness = 1.0f;
  EXPECT_TRUE(golden.lights(coloured));
  coloured.sky.clouds.mid = 0.2f;
  EXPECT_FALSE(golden.lights(coloured));
  // and a saved one keeps its sky
  fv::app::SavedLightPreset mine{.name = "Dusk", .environment = golden.environment, .sun = golden.sun, .sky = golden.sky};
  mine.sky.clouds = {.coverage = 0.7f, .kind = fv::scene::Clouds::Kind::Stratus, .seed = 3};
  mine.sky.night  = false;
  EXPECT_EQ(fv::app::readSavedPresets(fv::app::writeSavedPresets({mine})), (std::vector{mine}));
}
