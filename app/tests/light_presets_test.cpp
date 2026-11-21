#include "app/light_presets.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/constants.hpp>

#include <algorithm>

using fv::app::LightPreset;
using fv::app::lightPresets;
using fv::scene::Ground;
using fv::scene::Surroundings;

namespace {
const LightPreset& named(const char* label) {
  const auto all   = lightPresets();
  const auto found = std::ranges::find_if(all, [&](const LightPreset& p) { return p.label == QLatin1String(label); });
  EXPECT_NE(found, all.end()) << label;
  return *found;
}
}  // namespace

TEST(LightPresets, TheFirstIsHowTheLightStarts) {
  EXPECT_TRUE(lightPresets().front().lights(Surroundings{}));
}

TEST(LightPresets, OnePutOnIsTheOnlyOneThatLightsTheSceneAndTheGroundStays) {
  Surroundings before;
  before.ground.mode = Ground::Mode::Off;
  before.ground.fade = 7.0f;
  const auto presets = lightPresets();
  for(size_t i = 0; i < presets.size(); ++i) {
    const Surroundings after = presets[i].on(before);
    EXPECT_EQ(after.ground, before.ground) << presets[i].label.toStdString();
    for(size_t j = 0; j < presets.size(); ++j)
      EXPECT_EQ(presets[j].lights(after), i == j)
          << presets[i].label.toStdString() << " lit as " << presets[j].label.toStdString();
  }
}

TEST(LightPresets, EachSaysWhatItShows) {
  for(const LightPreset& preset : lightPresets()) {
    EXPECT_FALSE(preset.label.isEmpty());
    EXPECT_FALSE(preset.tip.isEmpty()) << preset.label.toStdString();
  }
}

TEST(LightPresets, APortraitsKeyIsASoftboxAndTheFurnaceHasNoSun) {
  const float degrees = 2.0f * named("Rembrandt").sun.halfAngle() * 180.0f / glm::pi<float>();
  EXPECT_NEAR(degrees, 20.0f, 0.01f);
  EXPECT_FALSE(named("White furnace").sun.on);
}
