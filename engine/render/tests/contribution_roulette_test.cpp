#include "engine/render/shaders/contribution_roulette.h"

#include <gtest/gtest.h>

#include <limits>

using fv::render::shaderio::contributionTraceChance;

TEST(ContributionRoulette, ATermBelowItsShareOfThePixelIsTracedInProportion) {
  // a pixel holding 2: a 5% share is 0.1, so a term of 0.025 is traced a quarter of the time
  EXPECT_FLOAT_EQ(contributionTraceChance(0.025f, 2.0f, 0.05f), 0.25f);
  // weighed by one over its chance, it adds the share's worth: at most a twentieth of the pixel
  EXPECT_FLOAT_EQ(0.025f / contributionTraceChance(0.025f, 2.0f, 0.05f), 0.1f);
}

TEST(ContributionRoulette, ATermAtItsShareOrAboveIsAlwaysTraced) {
  EXPECT_EQ(contributionTraceChance(0.1f, 2.0f, 0.05f), 1.0f);
  EXPECT_EQ(contributionTraceChance(5.0f, 2.0f, 0.05f), 1.0f);
}

TEST(ContributionRoulette, WithNothingToGoByEveryTermIsTraced) {
  EXPECT_EQ(contributionTraceChance(1e-6f, 0.0f, 0.05f), 1.0f);  // the pixel holds nothing yet
  EXPECT_EQ(contributionTraceChance(1e-6f, 2.0f, 0.0f), 1.0f);   // no roulette
}

TEST(ContributionRoulette, ATermThatAddsNothingIsntTraced) {
  EXPECT_EQ(contributionTraceChance(0.0f, 2.0f, 0.05f), 0.0f);
  EXPECT_EQ(contributionTraceChance(std::numeric_limits<float>::quiet_NaN(), 2.0f, 0.05f), 0.0f);
}
