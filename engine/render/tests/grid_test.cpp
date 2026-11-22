#include "engine/render/shaders/grid.h"

#include <gtest/gtest.h>

#include <cmath>

using namespace fv::render::shaderio;

TEST(Grid, ALineCoversThePixelItRunsThroughAndNoneBetween) {
  const float footprint = 0.001f;                                      // a millimetre a pixel: a close look
  EXPECT_FLOAT_EQ(gridLineCover(0.3f, kGridMinor, footprint), 1.0f);   // on a minor line
  EXPECT_FLOAT_EQ(gridLineCover(0.35f, kGridMinor, footprint), 0.0f);  // halfway between two
  EXPECT_NEAR(gridLineCover(0.3f + footprint, kGridMinor, footprint), 0.0f, 1e-4f);           // a whole pixel off: none
  EXPECT_NEAR(gridLineCover(0.3f + 0.75f * footprint, kGridMinor, footprint), 0.25f, 1e-3f);  // a quarter of the pixel
}

TEST(Grid, ItsLinesFadeAsTheirCellsShrinkOnScreen) {
  // a minor cell of 12 pixels and more: whole; of 6 and fewer: gone
  EXPECT_FLOAT_EQ(gridLineCover(0.0f, kGridMinor, kGridMinor / kGridCellPixels), 1.0f);
  EXPECT_FLOAT_EQ(gridLineCover(0.0f, kGridMinor, 2.0f * kGridMinor / kGridCellPixels), 0.0f);
  const float between = gridLineCover(0.0f, kGridMinor, 1.5f * kGridMinor / kGridCellPixels);
  EXPECT_GT(between, 0.0f);
  EXPECT_LT(between, 1.0f);
}

TEST(Grid, TheAxesAreDrawnInTheirColoursOverTheLinesAndKeptFarOff) {
  const float near = 0.001f;
  // on the X axis (z = 0) away from the Z axis: red
  const float4 x = gridColor({0.55f, 0.0f}, near);
  EXPECT_EQ(float3(x), kGridXColor);
  EXPECT_FLOAT_EQ(x.w, kGridAxisAlpha);
  // on the Z axis: blue
  const float4 z = gridColor({0.0f, 0.55f}, near);
  EXPECT_EQ(float3(z), kGridZColor);
  // a major line: grey, plainer than a minor one
  EXPECT_FLOAT_EQ(gridColor({1.0f, 0.55f}, near).w, kGridMajorAlpha);
  EXPECT_FLOAT_EQ(gridColor({0.3f, 0.55f}, near).w, kGridMinorAlpha);
  EXPECT_FLOAT_EQ(gridColor({0.35f, 0.55f}, near).w, 0.0f);
  // far off, where a metre is a pixel: the lines are gone, the axes are not
  EXPECT_FLOAT_EQ(gridColor({3.0f, 2.4f}, 1.0f).w, 0.0f);
  EXPECT_GT(gridColor({3.0f, 0.0f}, 1.0f).w, 0.0f);
}

TEST(Grid, FartherOffACoarserFamilyShowsAndTheNextPlainer) {
  // half a metre a pixel: a metre's cells are 2 pixels, gone; 10 m's are 20, the finest shown
  const float far = 0.5f;
  EXPECT_FLOAT_EQ(gridColor({1.0f, 3.3f}, far).w, 0.0f);
  EXPECT_FLOAT_EQ(gridColor({10.0f, 3.3f}, far).w, kGridMinorAlpha);
  EXPECT_FLOAT_EQ(gridColor({100.0f, 3.3f}, far).w, kGridMajorAlpha);
  // a kilometre's lines are still there a hundred metres a pixel off
  EXPECT_GT(gridColor({1000.0f, 3.3f}, 10.0f).w, 0.0f);
}

TEST(Grid, TheYAxisIsMetWhereARayPassesNearestIt) {
  // straight through it, a metre up, 5 m off
  const glm::vec3 through = gridYAxisNearest({0, 1, 5}, {0, 0, -1});
  EXPECT_FLOAT_EQ(through.x, 0.0f);
  EXPECT_FLOAT_EQ(through.y, 5.0f);
  EXPECT_FLOAT_EQ(through.z, 1.0f);
  // a metre beside it, looking down at 45 degrees: nearest a metre off, where the ray is at its height
  const glm::vec3 beside = gridYAxisNearest({1, 3, 2}, glm::normalize(glm::vec3(0, -1, -1)));
  EXPECT_NEAR(beside.x, 1.0f, 1e-5f);
  EXPECT_NEAR(beside.y, 2.0f * std::sqrt(2.0f), 1e-5f);
  EXPECT_NEAR(beside.z, 1.0f, 1e-5f);
  // along it, or away from it: never met
  EXPECT_LT(gridYAxisNearest({0, 1, 5}, {0, 1, 0}).y, 0.0f);
  EXPECT_LT(gridYAxisNearest({0, 1, 5}, {0, 0, 1}).y, 0.0f);
}