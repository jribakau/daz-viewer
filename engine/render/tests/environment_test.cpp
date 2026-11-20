#include "engine/render/environment.hpp"

#include "engine/render/studio.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <vector>

using namespace fv::render;

namespace {
// The solid angle a texel of row `y` spans in a `width` x `height` lat-long image
double texelSolidAngle(uint32_t y, uint32_t width, uint32_t height) {
  const double row = std::numbers::pi / height;
  return (std::cos(y * row) - std::cos((y + 1) * row)) * 2.0 * std::numbers::pi / width;
}

// What a sample's pdf adds up to over the sphere: each texel's pdf times its solid angle
double pdfOverSphere(const EnvironmentSampling& sampling, uint32_t width, uint32_t height) {
  double sum = 0.0;
  for(uint32_t y = 0; y < height; ++y)
    for(uint32_t x = 0; x < width; ++x)
      sum += sampling.pixels[size_t(y) * width + x].w * texelSolidAngle(y, width, height);
  return sum;
}

// How often the alias table picks each texel: a uniform pick of an entry keeps it with chance q, and
// otherwise takes its alias
std::vector<double> pickChances(const EnvironmentSampling& sampling) {
  const double        n = double(sampling.table.size());
  std::vector<double> chances(sampling.table.size(), 0.0);
  for(size_t i = 0; i < sampling.table.size(); ++i) {
    chances[i] += sampling.table[i].q / n;
    chances[sampling.table[i].alias] += (1.0 - sampling.table[i].q) / n;
  }
  return chances;
}
}  // namespace

TEST(Environment, AUniformImageIsSampledUniformlyOverTheSphere) {
  constexpr uint32_t           width = 16, height = 8;
  const std::vector<glm::vec4> grey(width * height, glm::vec4(0.5f, 0.5f, 0.5f, 1.0f));
  const EnvironmentSampling    sampling = environmentSampling(grey, width, height);
  ASSERT_EQ(sampling.table.size(), size_t(width) * height);
  for(const glm::vec4& texel : sampling.pixels) {
    EXPECT_NEAR(texel.w, 1.0 / (4.0 * std::numbers::pi), 1e-6);
    EXPECT_EQ(texel.x, 0.5f);  // the light is kept
  }
}

TEST(Environment, TheStudiosTexelsArePickedForTheirLightAndItsPdfCoversTheSphere) {
  const std::vector<glm::vec4> studio   = studioImage();
  const EnvironmentSampling    sampling = environmentSampling(studio, kStudioWidth, kStudioHeight);
  EXPECT_NEAR(pdfOverSphere(sampling, kStudioWidth, kStudioHeight), 1.0, 1e-4);

  // each texel is picked as often as its pdf over its solid angle says, all but a sliver: nvvk's
  // table is built in float, so a bright texel's share loses a little to rounding as the dim ones
  // are paired with it (the dimmest are then off by as much as 40%, of almost nothing)
  const std::vector<double> chances   = pickChances(sampling);
  double                    misplaced = 0.0;
  for(uint32_t y = 0; y < kStudioHeight; ++y)
    for(uint32_t x = 0; x < kStudioWidth; ++x) {
      const size_t i = size_t(y) * kStudioWidth + x;
      misplaced += std::abs(chances[i] - sampling.pixels[i].w * texelSolidAngle(y, kStudioWidth, kStudioHeight));
    }
  EXPECT_LT(misplaced / 2.0, 1e-4) << "this share of the picks goes to texels it isn't due to";
}

TEST(Environment, AnImageWithNoLightHasNoPdf) {
  const std::vector<glm::vec4> black(8 * 4, glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
  for(const glm::vec4& texel : environmentSampling(black, 8, 4).pixels)
    EXPECT_EQ(texel.w, 0.0f);
}
