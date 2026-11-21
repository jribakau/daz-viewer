#include "engine/render/shaders/shadow_ray.h"

#include <glm/glm.hpp>
#include <gtest/gtest.h>

using fv::render::shaderio::shadowRayFrom;

namespace {
constexpr float kFar       = 1e30f;
constexpr float kShortfall = 1e-4f;  // the path tracer's kEmitterShortfall
}  // namespace

TEST(ShadowRay, ARayFromALiftedPointStopsShortOfTheEmitterItWasDrawnOn) {
  // a wall 10 cm below an emitting panel, its shadow ray lifted 23 µm toward it: the light sample's
  // ray stops 10 µm short of the panel, so one as long from the lifted point would pass through it
  const glm::vec3 pos(0.0f), toLight(0.0f, 0.0f, 1.0f), origin(0.0f, 0.0f, 23e-6f);
  const float     panel = 0.1f, tMax = panel * (1.0f - kShortfall);
  ASSERT_GT((origin + toLight * tMax).z, panel);

  const auto ray = shadowRayFrom(origin, pos, toLight, tMax, kFar);
  const auto end = origin + ray.direction * ray.tMax;
  EXPECT_LT(end.z, panel);
  EXPECT_NEAR(end.z, tMax, 1e-7f);
}

TEST(ShadowRay, ARayLiftedAsideIsAimedAtWhereTheSamplesRayStops) {
  const glm::vec3 pos(0.0f), toLight = glm::normalize(glm::vec3(1.0f, 0.0f, 1.0f)), origin(-5e-5f, 1e-5f, 3e-5f);
  const float     tMax = 0.5f;

  const auto ray = shadowRayFrom(origin, pos, toLight, tMax, kFar);
  EXPECT_NEAR(glm::length(ray.direction), 1.0f, 1e-6f);
  const auto end = origin + ray.direction * ray.tMax, stop = pos + toLight * tMax;
  EXPECT_NEAR(glm::length(end - stop), 0.0f, 1e-6f);
}

TEST(ShadowRay, ARayTowardALightPastEverythingGoesOnAsItWasDrawn) {
  const glm::vec3 pos(0.0f), toLight(0.0f, 1.0f, 0.0f), origin(1e-4f, 2e-4f, 0.0f);

  const auto ray = shadowRayFrom(origin, pos, toLight, kFar, kFar);
  EXPECT_EQ(ray.direction, toLight);
  EXPECT_EQ(ray.tMax, kFar);
}

TEST(ShadowRay, ARayFromWhereItWouldStopGoesNowhere) {
  const glm::vec3 pos(0.0f), toLight(0.0f, 1.0f, 0.0f), origin(0.0f, 0.25f, 0.0f);

  const auto ray = shadowRayFrom(origin, pos, toLight, 0.25f, kFar);
  EXPECT_EQ(ray.tMax, 0.0f);
  EXPECT_EQ(ray.direction, toLight);
}
