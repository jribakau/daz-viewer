#include "engine/render/test_pattern.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <utility>

using fv::render::kTestPatternSweepSeconds;
using fv::render::PatternRect;
using fv::render::testPattern;

namespace {
bool inside(const PatternRect& r, uint32_t width, uint32_t height) {
  return r.x >= 0 && r.y >= 0 && r.width > 0 && r.height > 0 && uint64_t(r.x) + r.width <= width && uint64_t(r.y) + r.height <= height;
}
}  // namespace

TEST(TestPattern, EveryRectangleIsInsideTheViewportAtAnySizeAndTime) {
  const uint32_t sizes[][2] = {{1, 1},     {2, 1},      {1, 2},       {7, 3},      {23, 24},
                               {640, 360}, {1366, 768}, {3840, 2160}, {7680, 4320}};
  for(const auto& [w, h] : sizes)
    for(double t = 0; t <= 3 * kTestPatternSweepSeconds; t += 0.037)
      for(const PatternRect& r : testPattern(w, h, t))
        EXPECT_TRUE(inside(r, w, h)) << w << "x" << h << " at " << t << ": " << r.x << "," << r.y << " " << r.width
                                     << "x" << r.height;
}

TEST(TestPattern, AZeroSizeHasNothingToDraw) {
  EXPECT_TRUE(testPattern(0, 0, 1.0).empty());
  EXPECT_TRUE(testPattern(0, 100, 1.0).empty());
  EXPECT_TRUE(testPattern(100, 0, 1.0).empty());
}

TEST(TestPattern, ASquareSitsInEachCorner) {
  const uint32_t w = 1920, h = 1080, side = h / 8;
  const auto     rects = testPattern(w, h, 0.0);
  ASSERT_GE(rects.size(), 4u);
  for(const auto& [x, y] :
      {std::pair{0, 0}, std::pair{int(w - side), 0}, std::pair{0, int(h - side)}, std::pair{int(w - side), int(h - side)}}) {
    const bool found = std::any_of(rects.begin(), rects.end(), [&](const PatternRect& r) {
      return r.x == x && r.y == y && r.width == side && r.height == side;
    });
    EXPECT_TRUE(found) << "no corner square at " << x << "," << y;
  }
}

TEST(TestPattern, TheBarSweepsRightAndStartsOverEachPeriod) {
  const uint32_t w = 1920, h = 1080;
  auto           barX = [&](double t) { return testPattern(w, h, t).back().x; };  // the bar is drawn last

  EXPECT_EQ(barX(0.0), 0);
  EXPECT_LT(barX(0.25 * kTestPatternSweepSeconds), barX(0.5 * kTestPatternSweepSeconds));
  EXPECT_LT(barX(0.5 * kTestPatternSweepSeconds), barX(0.75 * kTestPatternSweepSeconds));
  EXPECT_EQ(barX(kTestPatternSweepSeconds), 0);
  // a time away from a pixel edge, so the period's rounding can't move it a pixel
  EXPECT_EQ(barX(0.31 * kTestPatternSweepSeconds), barX(2.31 * kTestPatternSweepSeconds));
  EXPECT_EQ(testPattern(w, h, 0.0).back().height, h);  // it spans the full height
}
