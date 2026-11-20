#include "engine/scene/camera.hpp"

#include <gtest/gtest.h>

#include <cmath>

using fv::scene::Bounds;
using fv::scene::OrbitCamera;

namespace {
Bounds box(glm::vec3 min, glm::vec3 max) {
  Bounds b;
  b.add(min);
  b.add(max);
  return b;
}
}  // namespace

TEST(OrbitCamera, FitLooksAtTheCentreFromFarEnoughThatTheWholeBoxIsInView) {
  const Bounds bounds = box({-3, 0, -1}, {5, 4, 2});
  OrbitCamera  camera;
  camera.fit(bounds);
  EXPECT_NEAR(glm::length(camera.target() - bounds.center()), 0.0f, 1e-5f);

  // every corner lies within the vertical field of view (and so the horizontal, at aspect 1 or wider)
  const glm::vec3 eye     = camera.eye();
  const glm::vec3 forward = glm::normalize(camera.target() - eye);
  for(int c = 0; c < 8; ++c) {
    const glm::vec3 corner((c & 1) ? bounds.max.x : bounds.min.x, (c & 2) ? bounds.max.y : bounds.min.y,
                           (c & 4) ? bounds.max.z : bounds.min.z);
    const float     angle = std::acos(glm::dot(forward, glm::normalize(corner - eye)));
    EXPECT_LT(angle, camera.fovY() * 0.5f) << "corner " << c;
  }
}

TEST(OrbitCamera, OrbitKeepsTheDistanceAndStopsShortOfThePoles) {
  OrbitCamera camera;
  camera.fit(box({-1, -1, -1}, {1, 1, 1}));
  const float distance = camera.distance();
  camera.orbit(123.0f, -45.0f);
  EXPECT_NEAR(glm::length(camera.eye() - camera.target()), distance, distance * 1e-5f);
  camera.orbit(0.0f, 1e6f);
  EXPECT_FLOAT_EQ(camera.pitch(), OrbitCamera::kMaxPitch);
  camera.orbit(0.0f, -1e6f);
  EXPECT_FLOAT_EQ(camera.pitch(), -OrbitCamera::kMaxPitch);
}

TEST(OrbitCamera, PanMovesEyeAndTargetTogetherAcrossTheView) {
  OrbitCamera camera;
  camera.fit(box({-1, -1, -1}, {1, 1, 1}));
  camera.orbit(57.0f, 20.0f);
  const glm::vec3 offset  = camera.eye() - camera.target();
  const glm::vec3 forward = glm::normalize(-offset);
  const glm::vec3 before  = camera.target();
  camera.pan(40.0f, -25.0f, 800.0f);
  const glm::vec3 moved = camera.target() - before;
  EXPECT_GT(glm::length(moved), 0.0f);
  EXPECT_NEAR(glm::dot(moved, forward), 0.0f, 1e-5f);  // across the view, not into it
  const glm::vec3 offsetAfter = camera.eye() - camera.target();
  EXPECT_NEAR(glm::length(offsetAfter - offset), 0.0f, 1e-5f);
}

TEST(OrbitCamera, DollyMovesInAndOutButNeverThroughTheTarget) {
  OrbitCamera camera;
  camera.fit(box({-1, -1, -1}, {1, 1, 1}));
  const float distance = camera.distance();
  camera.dolly(1.0f);
  EXPECT_FLOAT_EQ(camera.distance(), distance * OrbitCamera::kDollyPerStep);
  camera.dolly(-1.0f);
  EXPECT_NEAR(camera.distance(), distance, distance * 1e-5f);
  camera.dolly(1e4f);
  EXPECT_GT(camera.distance(), 0.0f);
}

TEST(OrbitCamera, TheRayFrameSpansTheFieldOfViewAndTheAspect) {
  OrbitCamera camera;
  camera.fit(box({-1, -1, -1}, {1, 1, 1}));
  const auto frame = camera.rayFrame(1920, 1080);
  EXPECT_NEAR(glm::length(frame.forward), 1.0f, 1e-5f);
  EXPECT_NEAR(glm::dot(frame.forward, frame.right), 0.0f, 1e-5f);
  EXPECT_NEAR(glm::dot(frame.forward, frame.up), 0.0f, 1e-5f);
  EXPECT_NEAR(glm::length(frame.up), std::tan(camera.fovY() * 0.5f), 1e-5f);
  EXPECT_NEAR(glm::length(frame.right) / glm::length(frame.up), 1920.0f / 1080.0f, 1e-4f);
  EXPECT_GT(frame.up.y, 0.0f);  // the image's up is the world's
}
