// The light mix's levels, and a light's colour from its temperature
#include "engine/scene/light_mix.hpp"

#include <gtest/gtest.h>

using fv::scene::LightMix;
using fv::scene::MixLevel;

TEST(SceneLightMix, ALevelIsItsStopsTimesItsTintAndNothingOff) {
  EXPECT_EQ(MixLevel{}.gain(), glm::vec3(1.0f));
  EXPECT_TRUE(MixLevel{}.neutral());
  const MixLevel brighter{.stops = 1.0f, .tint = glm::vec3(1.0f, 0.5f, 0.25f)};
  EXPECT_EQ(brighter.gain(), glm::vec3(2.0f, 1.0f, 0.5f));
  EXPECT_FALSE(brighter.neutral());
  EXPECT_EQ(MixLevel{.on = false}.gain(), glm::vec3(0.0f));
  // a file's level past the reach is held to it
  EXPECT_FLOAT_EQ(MixLevel{.stops = 20.0f}.gain().x, 256.0f);
}

TEST(SceneLightMix, ALampGroupPastTheThreeIsTheFirst) {
  LightMix mix;
  EXPECT_TRUE(mix.neutral());
  mix[LightMix::Group::Lamps2].stops = -1.0f;
  EXPECT_FALSE(mix.neutral());
  EXPECT_FLOAT_EQ(mix.lamp(1).gain().x, 0.5f);
  EXPECT_FLOAT_EQ(mix.lamp(0).gain().x, 1.0f);
  EXPECT_FLOAT_EQ(mix.lamp(7).gain().x, 1.0f);
}

TEST(SceneLightMix, TheSkyAndTheSunArentTheScenesToFlatten) {
  LightMix a, b;
  b[LightMix::Group::Sky].on    = false;
  b[LightMix::Group::Sun].stops = 2.0f;
  EXPECT_TRUE(a.sameInScene(b));
  b[LightMix::Group::Glow].stops = 1.0f;
  EXPECT_FALSE(a.sameInScene(b));
  b                               = a;
  b[LightMix::Group::Lamps3].tint = glm::vec3(0.5f);
  EXPECT_FALSE(a.sameInScene(b));
}

TEST(SceneLightMix, ATemperatureIsTheOldAppsColour) {
  // the old app's LIGHT_SWATCHES, kelvinToHex's
  EXPECT_EQ(fv::scene::kelvinSrgb(6500.0f), 0xfffefau);
  EXPECT_EQ(fv::scene::kelvinSrgb(1900.0f), 0xff8400u);
  EXPECT_EQ(fv::scene::kelvinSrgb(10000.0f), 0xcadaffu);
  // a candle's is the coldest the fit is taken at
  EXPECT_EQ(fv::scene::kelvinSrgb(10.0f), fv::scene::kelvinSrgb(fv::scene::kLeastKelvin));
}
