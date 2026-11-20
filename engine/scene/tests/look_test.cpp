#include "engine/scene/look.hpp"

#include <gtest/gtest.h>

using fv::scene::Look;

TEST(Look, IsNeutralAtTheAppsExposureByDefault) {
  const Look look;
  EXPECT_EQ(look.toneMap, Look::ToneMap::Neutral);
  EXPECT_FLOAT_EQ(look.exposure, 1.0f);
  EXPECT_FLOAT_EQ(look.toneMapExposure(), 1.0f);
}

// The app's tmExposure: only ACES takes the exposure over 0.6
TEST(Look, OnlyAcesTakesTheExposureOverThreesDivisor) {
  EXPECT_FLOAT_EQ(Look({.toneMap = Look::ToneMap::Neutral, .exposure = 0.65f}).toneMapExposure(), 0.65f);
  EXPECT_FLOAT_EQ(Look({.toneMap = Look::ToneMap::Aces, .exposure = 0.65f}).toneMapExposure(), 0.65f / 0.6f);
}
