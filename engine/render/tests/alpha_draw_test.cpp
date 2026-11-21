#include "engine/render/shaders/alpha_draw.h"

#include <gtest/gtest.h>

#include <cstdint>

using namespace fv::render::shaderio;

TEST(AlphaDraw, AHashsDrawStaysBelowOneSoAWholeOpacityIsAlwaysKept) {
  EXPECT_EQ(alphaDrawOf(0u), 0.0f);
  EXPECT_LT(alphaDrawOf(UINT32_MAX), 1.0f);
  EXPECT_FLOAT_EQ(alphaDrawOf(0x80000000u), 0.5f);
  EXPECT_LT(alphaDrawOf(0x7FFFFFFFu), alphaDrawOf(0x80000000u));
}

TEST(AlphaDraw, BarycentricsFallInOneOfTheCellsEvenAtTheEdges) {
  constexpr uint32_t kLast = kAlphaHashCells - 1;
  EXPECT_EQ(alphaCell(0.0f, 0.0f), 0u);
  EXPECT_EQ(alphaCell(-0.01f, 1.0f), kLast);  // rounding past a corner stays at the edge's cell
  EXPECT_EQ(alphaCell(1.0f, 0.0f), kLast * kAlphaHashCells);
  EXPECT_EQ(alphaCell(0.5f, 0.25f), 32u * kAlphaHashCells + 16u);
  EXPECT_LT(alphaCell(2.0f, 2.0f), kAlphaHashCells * kAlphaHashCells);
}

TEST(AlphaDraw, CellsTooFineToShowAreHashedAndCellsAPixelWideOrMoreAreFilms) {
  constexpr float kCone = 0.002f;               // a pixel two millimetres across where the ray meets the triangle
  EXPECT_EQ(filmChance(0.0001f, kCone), 0.0f);  // a hair card's cells
  EXPECT_EQ(filmChance(kCellsHiddenBelow * kCone, kCone), 0.0f);
  EXPECT_EQ(filmChance(kCellsShowFrom * kCone, kCone), 1.0f);
  EXPECT_EQ(filmChance(0.015f, kCone), 1.0f);  // a pane of two triangles a metre wide
  const float between = 0.5f * (kCellsHiddenBelow + kCellsShowFrom) * kCone;
  EXPECT_NEAR(filmChance(between, kCone), 0.5f, 1e-6f);
  EXPECT_LT(filmChance(0.9f * between, kCone), filmChance(between, kCone));  // finer cells, fewer films
}

TEST(AlphaDraw, WithoutAConeEveryCellShows) {
  EXPECT_EQ(filmChance(1e-6f, 0.0f), 1.0f);
}

TEST(AlphaDraw, AShadowRaysRouletteLeavesItsShareAsItIsAboveTheThreshold) {
  EXPECT_EQ(shadowRoulette(0.5f, 0.99f), 0.5f);
  EXPECT_EQ(shadowRoulette(kShadowRouletteBelow, 0.99f), kShadowRouletteBelow);
  EXPECT_EQ(shadowRoulette(0.0f, 0.0f), 0.0f);
}

TEST(AlphaDraw, AShadowRaysRouletteAveragesToItsShareBelowTheThreshold) {
  // over draws spread evenly through [0, 1), what survives averages to the share it was
  constexpr int kDraws = 10000;
  for(const float share : {0.001f, 0.01f, 0.03f, 0.049f}) {
    double sum = 0.0;
    for(int i = 0; i < kDraws; ++i)
      sum += shadowRoulette(share, (float(i) + 0.5f) / float(kDraws));
    EXPECT_NEAR(sum / kDraws, share, 1e-5) << share;
  }
}
