#include "engine/render/develop_pass.hpp"

#include <gtest/gtest.h>

using fv::render::developInputRows;
using fv::scene::Look;

namespace {
// What the develop pass makes of `light` before the tone map
glm::vec3 seen(const Look& look, glm::vec3 light) {
  const auto rows = developInputRows(look);
  return {glm::dot(rows[0], light), glm::dot(rows[1], light), glm::dot(rows[2], light)};
}
}  // namespace

TEST(Develop, AtTheNeutralWhiteBalanceTheLightIsOnlyExposed) {
  // 6500 K with no tint changes no colour, unlike the old renderer's, which left it 2% green
  const glm::vec3 light(0.8f, 0.3f, 0.1f);
  const glm::vec3 out = seen(Look{.exposure = 2.0f}, light);
  for(int c = 0; c < 3; ++c)
    EXPECT_NEAR(out[c], 2.0f * light[c], 1e-5f) << c;
  // ACES takes the exposure scaled, as the old renderer did
  EXPECT_NEAR(seen(Look{.toneMap = Look::ToneMap::Aces}, glm::vec3(1.0f)).y, Look::kAcesExposureScale, 1e-3f);
}

TEST(Develop, AWhiteBalanceUnderTheLightsCoolsThePictureAndOneOverItWarmsIt) {
  const glm::vec3 cooler = seen(Look{.whiteBalanceK = 3000.0f}, glm::vec3(1.0f));
  EXPECT_GT(cooler.z, cooler.y);
  EXPECT_GT(cooler.y, cooler.x);
  const glm::vec3 warmer = seen(Look{.whiteBalanceK = 9000.0f}, glm::vec3(1.0f));
  EXPECT_GT(warmer.x, warmer.y);
  EXPECT_GT(warmer.y, warmer.z);
}

TEST(Develop, TheTintRunsFromGreenToMagenta) {
  const glm::vec3 magenta = seen(Look{.tint = Look::kMaxTint}, glm::vec3(1.0f));
  EXPECT_GT(0.5f * (magenta.x + magenta.z), magenta.y);
  const glm::vec3 green = seen(Look{.tint = -Look::kMaxTint}, glm::vec3(1.0f));
  EXPECT_LT(0.5f * (green.x + green.z), green.y);
}

TEST(Develop, AWhiteBalancePastTheRenderersRangeIsTakenAtItsEdge) {
  const glm::vec3 edge = seen(Look{.whiteBalanceK = Look::kMinWhiteBalanceK}, glm::vec3(1.0f));
  const glm::vec3 past = seen(Look{.whiteBalanceK = 100.0f}, glm::vec3(1.0f));
  for(int c = 0; c < 3; ++c)
    EXPECT_FLOAT_EQ(past[c], edge[c]) << c;
}
