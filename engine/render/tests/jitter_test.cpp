#include "engine/render/jitter.hpp"

#include <gtest/gtest.h>

#include <set>
#include <utility>

using fv::render::dlssJitter;
using fv::render::radicalInverse;

TEST(Jitter, TheRadicalInverseMirrorsTheDigits) {
  EXPECT_FLOAT_EQ(radicalInverse(1, 2), 0.5f);
  EXPECT_FLOAT_EQ(radicalInverse(2, 2), 0.25f);
  EXPECT_FLOAT_EQ(radicalInverse(3, 2), 0.75f);
  EXPECT_FLOAT_EQ(radicalInverse(1, 3), 1.0f / 3.0f);
  EXPECT_FLOAT_EQ(radicalInverse(5, 3), 7.0f / 9.0f);  // 12 in base 3: 0.21
  EXPECT_EQ(radicalInverse(0, 2), 0.0f);
}

TEST(Jitter, SixFramesInARowCoverATwoByThreeGridOfThePixel) {
  for(uint32_t start : {1u, 7u, 100u}) {
    std::set<std::pair<int, int>> cells;
    for(uint32_t frame = start; frame < start + 6; ++frame) {
      const glm::vec2 j = dlssJitter(frame);
      ASSERT_GE(j.x, -0.5f);
      ASSERT_LT(j.x, 0.5f);
      ASSERT_GE(j.y, -0.5f);
      ASSERT_LT(j.y, 0.5f);
      cells.insert({int((j.x + 0.5f) * 2.0f), int((j.y + 0.5f) * 3.0f)});
    }
    EXPECT_EQ(cells.size(), 6u) << "from frame " << start;
  }
}
