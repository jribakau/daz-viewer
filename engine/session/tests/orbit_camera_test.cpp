#include "engine/session/orbit_camera.hpp"

#include <gtest/gtest.h>

#include <cmath>

using fv::scene::Bounds;
using fv::scene::Framing;
using fv::session::OrbitCamera;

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
  camera.fit(bounds, {}, 1.0f);
  EXPECT_NEAR(glm::length(camera.target() - bounds.center()), 0.0f, 1e-5f);

  // every corner lies within the field of view (as wide as it is tall, at aspect 1)
  const glm::vec3 eye     = camera.eye();
  const glm::vec3 forward = glm::normalize(camera.target() - eye);
  for(int c = 0; c < 8; ++c) {
    const glm::vec3 corner((c & 1) ? bounds.max.x : bounds.min.x, (c & 2) ? bounds.max.y : bounds.min.y,
                           (c & 4) ? bounds.max.z : bounds.min.z);
    const float     angle = std::acos(glm::dot(forward, glm::normalize(corner - eye)));
    EXPECT_LT(angle, std::atan(camera.view().lens.tanHalf(1.0f).y)) << "corner " << c;
  }
}

TEST(OrbitCamera, FitFillsTheFrameNotTheWholeView) {
  OrbitCamera camera;
  camera.fit(box({-1, -1, -1}, {1, 1, 1}), {}, 1.5f);
  const float wide = camera.distance();
  // a 9:16 frame's width spans less than the 3:2 view's height: the box must stand farther off to fit it
  camera.fit(box({-1, -1, -1}, {1, 1, 1}), Framing{.aspect = 9.0f / 16.0f}, 1.5f);
  EXPECT_NEAR(camera.distance() / wide, (1.0f / 1.5f) / (9.0f / 16.0f), 0.05f);  // about the narrow sides' ratio
  EXPECT_GT(camera.distance(), wide);
}

TEST(OrbitCamera, OrbitKeepsTheDistanceAndStopsShortOfThePoles) {
  OrbitCamera camera;
  camera.fit(box({-1, -1, -1}, {1, 1, 1}), {}, 1.0f);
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
  camera.fit(box({-1, -1, -1}, {1, 1, 1}), {}, 1.0f);
  camera.orbit(57.0f, 20.0f);
  const glm::vec3 offset  = camera.eye() - camera.target();
  const glm::vec3 forward = glm::normalize(-offset);
  const glm::vec3 before  = camera.target();
  camera.pan(40.0f, -25.0f, 1200.0f, 800.0f, {});
  const glm::vec3 moved = camera.target() - before;
  EXPECT_GT(glm::length(moved), 0.0f);
  EXPECT_NEAR(glm::dot(moved, forward), 0.0f, 1e-5f);  // across the view, not into it
  const glm::vec3 offsetAfter = camera.eye() - camera.target();
  EXPECT_NEAR(glm::length(offsetAfter - offset), 0.0f, 1e-5f);
}

TEST(OrbitCamera, DollyMovesInAndOutButNeverThroughTheTarget) {
  OrbitCamera camera;
  camera.fit(box({-1, -1, -1}, {1, 1, 1}), {}, 1.0f);
  const float distance = camera.distance();
  camera.dolly(1.0f);
  EXPECT_FLOAT_EQ(camera.distance(), distance * OrbitCamera::kDollyPerStep);
  camera.dolly(-1.0f);
  EXPECT_NEAR(camera.distance(), distance, distance * 1e-5f);
  camera.dolly(1e4f);
  EXPECT_GT(camera.distance(), 0.0f);
}

TEST(OrbitCamera, ItStandsWhereAViewSaysWithItsLensAndGivesThatViewBack) {
  OrbitCamera     camera;
  const glm::vec3 eye(-0.09638f, 0.84045f, 5.37753f), target(1e-05f, 0.80744f, 0.01634f);  // the port test's view
  camera.setView({.eye = eye, .target = target, .lens = {.focalLengthMm = 85.0f}});
  EXPECT_NEAR(glm::distance(camera.eye(), eye), 0.0f, 1e-5f);
  EXPECT_NEAR(glm::distance(camera.view().target, target), 0.0f, 1e-6f);
  EXPECT_FLOAT_EQ(camera.view().lens.focalLengthMm, 85.0f);
  // straight down is short of the pole, as an orbit is
  camera.setView({.eye = {0, 10, 0}, .target = {0, 0, 0}});
  EXPECT_FLOAT_EQ(camera.pitch(), OrbitCamera::kMaxPitch);
}
