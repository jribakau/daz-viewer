// Local exposure's grid and curve (shaders/local_exposure.h) as C++, and the whole stage, run here on
// the CPU as local_exposure.slang and the develop pass run it on the GPU: the curve leaves the
// mid-tones alone and never lets one tone overtake another, a flat picture gets the curve's gain, an
// edge between a dark region and a bright one gets no halo, and a region's texture keeps its contrast.
#include "engine/render/shaders/local_exposure.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace fv::render::shaderio;

namespace {

// A picture of exposed luminances: the grid reads nothing else
struct Luminance {
  int                w = 0, h = 0;
  std::vector<float> px;

  Luminance(int width, int height, float value)
      : w(width)
      , h(height)
      , px(size_t(width) * size_t(height), value) {}
  float&       at(int x, int y) { return px[size_t(y) * size_t(w) + size_t(x)]; }
  const float& at(int x, int y) const { return px[size_t(y) * size_t(w) + size_t(x)]; }
};

// A luminance `stops` from mid grey
float level(float stops) {
  return kLocalExposureMidGrey * std::exp2(stops);
}

// Each pixel's gain in stops at exposure 1, as localExposureSplat, localExposureBlur and the develop
// pass give it
std::vector<float> gains(const Luminance& picture, float shadows, float highlights) {
  const int        cell   = localExposureCellSize(picture.h);
  const int        cellsX = localExposureCells(picture.w, cell), cellsY = localExposureCells(picture.h, cell);
  const size_t     n = size_t(cellsX) * size_t(cellsY) * kLocalExposureBins;
  std::vector<int> sum(n, 0), count(n, 0);
  const int        blocks = cell / 2;
  for(int by = 0; by * 2 < picture.h; by++)
    for(int bx = 0; bx * 2 < picture.w; bx++) {
      // the block's mean, as the bilinear tap at its middle gives it, the edge clamped
      float mean = 0.0f;
      for(int dy = 0; dy < 2; dy++)
        for(int dx = 0; dx < 2; dx++)
          mean += 0.25f * picture.at(std::min(bx * 2 + dx, picture.w - 1), std::min(by * 2 + dy, picture.h - 1));
      const float s = localExposureStops(mean, 1.0f);
      const int   i = localExposureIndex(bx / blocks, by / blocks, localExposureBin(s), cellsX);
      sum[size_t(i)] += localExposureFixed(s);
      count[size_t(i)] += 1;
    }
  std::vector<glm::vec2> grid(n);
  for(size_t i = 0; i < n; i++)
    grid[i] = glm::vec2(float(sum[i]) / kLocalExposureFixed, float(count[i]));

  std::vector<glm::vec2> regions(n, glm::vec2(0.0f));
  for(int cy = 0; cy < cellsY; cy++)
    for(int cx = 0; cx < cellsX; cx++)
      for(int bin = 0; bin < kLocalExposureBins; bin++) {
        glm::vec2 blurred(0.0f);
        for(int dy = -1; dy <= 1; dy++)
          for(int dx = -1; dx <= 1; dx++)
            for(int dz = -1; dz <= 1; dz++) {
              const int x = std::clamp(cx + dx, 0, cellsX - 1), y = std::clamp(cy + dy, 0, cellsY - 1);
              const int z = std::clamp(bin + dz, 0, kLocalExposureBins - 1);
              blurred += localExposureBlurWeight(dx) * localExposureBlurWeight(dy) * localExposureBlurWeight(dz)
                         * grid[size_t(localExposureIndex(x, y, z, cellsX))];
            }
        regions[size_t(localExposureIndex(cx, cy, bin, cellsX))] = blurred;
      }

  std::vector<float> out(picture.px.size());
  for(int y = 0; y < picture.h; y++)
    for(int x = 0; x < picture.w; x++) {
      const float stops = localExposureStops(picture.at(x, y), 1.0f);
      out[size_t(y) * size_t(picture.w) + size_t(x)] =
          localExposureGain(localExposureLevel(regions.data(), cellsX, cellsY, cell, x, y, stops), shadows, highlights);
    }
  return out;
}

}  // namespace

// Within the knee nothing moves; past it shadows only rise and highlights only fall, by at most
// kLocalExposureMostGain, smoothly; and a region's new level never falls as its old one rises
TEST(LocalExposure, TheCurveLeavesMidTonesAloneAndKeepsTonesInOrder) {
  const float step = 0.01f;
  for(float v = -(kLocalExposureKnee - kLocalExposureSoft); v <= kLocalExposureKnee - kLocalExposureSoft; v += step)
    EXPECT_EQ(localExposureGain(v, 1.0f, 1.0f), 0.0f) << v;
  for(float shadows : {0.0f, 0.3f, 0.7f, 1.0f})
    for(float highlights : {0.0f, 0.3f, 0.7f, 1.0f}) {
      float before = -kLocalExposureReach + localExposureGain(-kLocalExposureReach, shadows, highlights);
      float gain   = localExposureGain(-kLocalExposureReach, shadows, highlights);
      for(float v = -kLocalExposureReach; v <= kLocalExposureReach; v += step) {
        const float g = localExposureGain(v, shadows, highlights);
        EXPECT_LE(std::abs(g), kLocalExposureMostGain);
        if(highlights == 0.0f)
          EXPECT_GE(g, 0.0f) << "lift alone darkened " << v;
        if(shadows == 0.0f)
          EXPECT_LE(g, 0.0f) << "hold alone brightened " << v;
        EXPECT_GE(v + g, before - 1e-5f) << "tones crossed at " << v << " (" << shadows << ", " << highlights << ")";
        EXPECT_LE(std::abs(g - gain), kLocalExposureSlope * step + 1e-5f) << "a jump at " << v;  // no corner, no step
        before = v + g;
        gain   = g;
      }
    }
  // far out the gain is the cap; at an amount, its share of each stop past the knee
  EXPECT_FLOAT_EQ(localExposureGain(-10.0f, 1.0f, 0.0f), kLocalExposureMostGain);
  EXPECT_FLOAT_EQ(localExposureGain(10.0f, 0.0f, 1.0f), -kLocalExposureMostGain);
  EXPECT_NEAR(localExposureGain(-4.0f, 0.5f, 0.0f), 0.5f * kLocalExposureSlope * (4.0f - kLocalExposureKnee), 1e-5f);
}

// The grid follows the picture's height, and its bins cover the stops it is built for
TEST(LocalExposure, TheGridsSizes) {
  EXPECT_EQ(localExposureCellSize(1395), 36);  // 35, made even for the splat's 2x2 blocks
  EXPECT_EQ(localExposureCellSize(2160), 54);
  EXPECT_EQ(localExposureCellSize(200), kLocalExposureLeastCell);
  EXPECT_EQ(localExposureCells(2160, 36), 60);
  EXPECT_EQ(localExposureCells(1395, 36), 39);  // the last cell part off the picture
  EXPECT_EQ(localExposureBin(kLocalExposureLowest), 0);
  EXPECT_EQ(localExposureBin(-kLocalExposureReach), 0);
  EXPECT_EQ(localExposureBin(kLocalExposureReach), kLocalExposureBins - 1);
  const float binStops = (kLocalExposureHighest - kLocalExposureLowest) / float(kLocalExposureBins);
  for(int b = 0; b < kLocalExposureBins; b++) {
    const float centre = kLocalExposureLowest + (float(b) + 0.5f) * binStops;
    EXPECT_EQ(localExposureBin(centre), b);
    EXPECT_NEAR(localExposureBinCoord(centre), float(b), 1e-4f);
  }
  EXPECT_NEAR(localExposureStops(level(-3.0f), 1.0f), -3.0f, 1e-5f);
  EXPECT_NEAR(localExposureStops(level(-3.0f), 2.0f), -2.0f, 1e-5f);  // counted after the exposure
  EXPECT_EQ(localExposureStops(0.0f, 1.0f), -kLocalExposureReach);
  EXPECT_EQ(localExposureFixed(-1.5f), -384);
}

// A flat picture is one region: every pixel gets the curve's gain at its level
TEST(LocalExposure, AFlatPictureGetsTheCurvesGain) {
  for(float stops : {-6.0f, -4.0f, -1.5f, 0.0f, 2.0f, 5.0f}) {
    const Luminance          picture(320, 200, level(stops));
    const std::vector<float> g    = gains(picture, 0.8f, 0.6f);
    const float              want = localExposureGain(stops, 0.8f, 0.6f);
    for(float gain : g)
      ASSERT_NEAR(gain, want, 0.01f) << stops;
  }
}

// A dark region against a bright one: each side gets its own region's gain up to the edge, where a
// plain blur would mix them over a cell or two either way
TEST(LocalExposure, AnEdgeGetsNoHalo) {
  constexpr int kEdge = 157;  // inside a cell, and across a 2x2 block
  for(const glm::vec2 sides : {glm::vec2(-5.0f, 0.0f), glm::vec2(-5.0f, 4.0f), glm::vec2(-2.5f, 3.5f)}) {
    Luminance picture(320, 200, 0.0f);
    for(int y = 0; y < picture.h; y++)
      for(int x = 0; x < picture.w; x++)
        picture.at(x, y) = level(x < kEdge ? sides.x : sides.y);
    const std::vector<float> g = gains(picture, 1.0f, 1.0f);
    const float dark = localExposureGain(sides.x, 1.0f, 1.0f), bright = localExposureGain(sides.y, 1.0f, 1.0f);
    // the splat's 2x2 block across the edge (pixels 156 and 157) is a sample between the sides'
    // levels, a bin or so below the bright one past the knee: within 8 pixels of the edge on that side,
    // a fringe of at most 0.07 stops; everywhere else, each side's own gain
    for(int y = 0; y < picture.h; y++)
      for(int x = 0; x < picture.w; x++)
        ASSERT_NEAR(g[size_t(y) * size_t(picture.w) + size_t(x)], x < kEdge ? dark : bright,
                    (x >= kEdge && x < kEdge + 8) ? 0.07f : 0.02f)
            << "(" << x << ", " << y << ") between " << sides.x << " and " << sides.y;
  }
}

// Fine texture inside a dark region keeps most of its contrast: the region is lifted as one, where a
// curve on each pixel alone would take back kLocalExposureSlope of it
TEST(LocalExposure, ARegionsTextureKeepsItsContrast) {
  Luminance picture(320, 200, 0.0f);
  for(int y = 0; y < picture.h; y++)
    for(int x = 0; x < picture.w; x++)
      picture.at(x, y) = level(-5.0f + (((x + y) & 1) != 0 ? 0.25f : -0.25f));  // a checker, half a stop
  const std::vector<float> g      = gains(picture, 1.0f, 0.0f);
  double                   before = 0.0, after = 0.0;
  int                      pairs = 0;
  for(int y = 40; y < 160; y++)
    for(int x = 40; x < 280; x += 2) {
      const size_t i  = size_t(y) * size_t(picture.w) + size_t(x);
      const float  s0 = localExposureStops(picture.at(x, y), 1.0f), s1 = localExposureStops(picture.at(x + 1, y), 1.0f);
      before += std::abs(s1 - s0);
      after += std::abs((s1 + g[i + 1]) - (s0 + g[i]));
      pairs++;
    }
  before /= pairs;
  after /= pairs;
  EXPECT_NEAR(before, 0.5, 1e-3);
  EXPECT_GT(after, 0.8 * before) << "the texture flattened";
  EXPECT_LE(after, before + 1e-3) << "the texture sharpened";
  // and the region rose by about the curve's gain at its level
  EXPECT_NEAR(g[size_t(100) * size_t(picture.w) + 100], localExposureGain(-5.0f, 1.0f, 0.0f), 0.15f);
}
