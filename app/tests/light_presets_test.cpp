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

TEST(LightPresets, TheFirstIsHowTheLightStarts) {
  EXPECT_TRUE(presets().front().lights(Surroundings{}));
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
