#include "engine/scene/color.hpp"

#include <gtest/gtest.h>

#include <limits>

using fv::scene::linearFromSrgb;
using fv::scene::srgbFromLinear;

TEST(Color, EveryEightBitColourComesBackAsItWas) {
  for(uint32_t v = 0; v < 256; ++v) {
    const uint32_t rgb = v << 16 | (255 - v) << 8 | (v * 7 % 256);
    EXPECT_EQ(srgbFromLinear(linearFromSrgb(rgb)), rgb) << std::hex << rgb;
  }
}

TEST(Color, ALinearColourIsTakenWithinZeroToOne) {
  EXPECT_EQ(srgbFromLinear(glm::vec3(2.0f, -1.0f, std::numeric_limits<float>::quiet_NaN())), 0xff0000u);
  EXPECT_EQ(srgbFromLinear(glm::vec3(0.5f)), 0xbcbcbcu);  // linear middle grey: sRGB 188
}
