// The haze's sampling (shaders/haze.h, the old renderer's haze.h.slang): its extinction from the visibility,
// the transmittance's and the equiangular draws against their densities, and the uneven haze's height
// integrated exactly along a ray and inverted
#include "engine/render/shaders/haze.h"

#include <gtest/gtest.h>

#include <cmath>
#include <random>

using namespace fv::render::shaderio;

namespace {
// a density integrated over [t0, t1] by the midpoint rule
template <class Pdf>
double integral(Pdf pdf, float t0, float t1, int steps = 20000) {
  double     sum = 0.0;
  const auto dt  = double(t1 - t0) / steps;
  for(int i = 0; i < steps; ++i)
    sum += pdf(float(t0 + (i + 0.5) * dt)) * dt;
  return sum;
}
}  // namespace

TEST(Haze, AtItsVisibilityADarkObjectKeepsTwoPercent) {
  for(const float visibility : {5.0f, 100.0f, 2000.0f})
    EXPECT_NEAR(std::exp(-hazeExtinctionFromVisibility(visibility) * visibility), 0.02, 1e-5);
  EXPECT_EQ(hazeExtinctionFromVisibility(0.0f), 0.0f);
}

TEST(Haze, ItsSeriesKeepTheirDigitsNearZero) {
  for(const float x : {1e-6f, 1e-3f, 0.05f, 0.099f, 0.5f, 3.0f}) {
    EXPECT_NEAR(hazeOneMinusExp(x), -std::expm1(-double(x)), 2e-8 + 1e-6 * x) << x;
    if(x < 1.0f)
      EXPECT_NEAR(hazeMinusLogOneMinus(x), -std::log1p(-double(x)), 2e-8 + 1e-6 * x) << x;
  }
}

TEST(Haze, ThePhaseFunctionIntegratesToOne) {
  for(const float g : {0.0f, 0.5f, 0.9f}) {
    // over the sphere: 2 pi times the integral over cos theta
    const double total = 2.0 * 3.14159265 * integral([g](float c) { return hazePhase(c, g); }, -1.0f, 1.0f, 200000);
    EXPECT_NEAR(total, 1.0, 2e-3) << g;
  }
  // at a glow of 0.7, far more light on than back (the old renderer's 180 to 1)
  EXPECT_GT(hazePhase(1.0f, 0.7f) / hazePhase(-1.0f, 0.7f), 150.0f);
}

TEST(Haze, EachDrawMatchesItsDensity) {
  const float     sigma = 0.04f, t0 = 1.0f, t1 = 30.0f;
  const HazeGuide guide = hazeGuide(float3(0.0f), float3(0.0f, 0.0f, 1.0f), t0, t1, float3(0.05f, 0.0f, 12.0f), true);
  ASSERT_TRUE(guide.on);
  EXPECT_NEAR(integral([&](float t) { return hazeDistancePdf(t, sigma, t0, t1, guide); }, t0, t1, 400000), 1.0, 2e-3);
  EXPECT_NEAR(integral([&](float t) { return hazeDistancePdf(t, sigma, t0, t1, hazeNoGuide()); }, t0, t1), 1.0, 1e-4);
  // drawn by the transmittance, what the segment scatters in all: 1 - e^(-sigma (t1 - t0)) each sample
  EXPECT_NEAR(hazeScatterWeight(10.0f, sigma, t0, t1, hazeNoGuide()), -std::expm1(-sigma * (t1 - t0)), 1e-5);
  // the draws land as their densities say: the share drawn below the middle
  std::mt19937                          random(7);
  std::uniform_real_distribution<float> u(0.0f, 1.0f);
  const float                           middle = 0.5f * (t0 + t1);
  int                                   below  = 0;
  constexpr int                         kDraws = 200000;
  for(int i = 0; i < kDraws; ++i)
    below += hazeSampleDistance(u(random), u(random), sigma, t0, t1, guide) < middle ? 1 : 0;
  EXPECT_NEAR(double(below) / kDraws,
              integral([&](float t) { return hazeDistancePdf(t, sigma, t0, t1, guide); }, t0, middle, 200000), 5e-3);
}

TEST(Haze, AHeightsDepthIsItsFactorsIntegral) {
  const HazeShape shape{.floorY = 0.0f, .invHeight = 1.0f / 2.0f, .patches = 0.0f, .invPatchSize = 0.0f};
  // rising out of the floor, falling into it, level, and crossing below it
  const float3 dirs[] = {glm::normalize(float3(1.0f, 0.4f, 0.0f)), glm::normalize(float3(1.0f, -0.3f, 0.2f)),
                         float3(1.0f, 0.0f, 0.0f), glm::normalize(float3(0.2f, -1.0f, 0.0f))};
  const float3 o(0.0f, 1.5f, 0.0f);
  for(const float3& d : dirs) {
    const double numeric = integral([&](float t) { return hazeHeightFactor(shape, o.y + d.y * t); }, 0.5f, 12.0f, 200000);
    EXPECT_NEAR(hazeHeightDepth(shape, o, d, 0.5f, 12.0f), numeric, 2e-4 * numeric + 1e-5);
    // and inverted: the distance it reaches a share of that depth at
    for(const float share : {0.1f, 0.5f, 0.9f}) {
      const float tau = share * hazeHeightDepth(shape, o, d, 0.5f, 12.0f);
      const float t   = hazeHeightInvert(shape, o, d, 0.5f, 12.0f, tau);
      EXPECT_NEAR(hazeHeightDepth(shape, o, d, 0.5f, t), tau, 1e-3f * tau + 1e-5f);
    }
  }
}

TEST(Haze, AnUnevenColumnsDensityIntegratesToOne) {
  const HazeShape  shape{.floorY = 0.0f, .invHeight = 1.0f / 3.0f, .patches = 0.6f, .invPatchSize = 0.5f};
  const float3     o(0.0f, 1.7f, 0.0f), d = glm::normalize(float3(1.0f, -0.05f, 0.3f));
  const float      sigma = 0.08f, t0 = 0.0f, t1 = 25.0f;
  const HazeColumn column = hazeColumn(shape, o, d, t0, t1, 0.37f);
  ASSERT_GT(column.total, 0.0f);
  EXPECT_NEAR(integral([&](float t) { return hazeColumnDistancePdf(shape, column, o, d, sigma, t0, t, hazeNoGuide()); }, t0, t1, 200000),
              1.0, 5e-3);
}

TEST(Haze, AReservoirKeepsItsCandidatesByTheirWeights) {
  // three candidates, weights 1, 3 and 0: the second kept three times as often as the first, the third never
  std::mt19937                          random(3);
  std::uniform_real_distribution<float> u(0.0f, 1.0f);
  int                                   kept[3]   = {0, 0, 0};
  const float                           weights[] = {1.0f, 3.0f, 0.0f};
  for(int i = 0; i < 100000; ++i) {
    HazeReservoir r     = hazeReservoir();
    int           which = -1;
    for(int c = 0; c < 3; ++c) {
      r = hazeReservoirTake(r, weights[c], hazeReservoirNeedsDraw(r, weights[c]) ? u(random) : 0.0f);
      if(r.taken)
        which = c;
    }
    ++kept[which];
    EXPECT_NEAR(hazeReservoirWeight(r, 3), 4.0f / (3.0f * r.kept), 1e-5f);
  }
  EXPECT_NEAR(double(kept[1]) / kept[0], 3.0, 0.1);
  EXPECT_EQ(kept[2], 0);
}
