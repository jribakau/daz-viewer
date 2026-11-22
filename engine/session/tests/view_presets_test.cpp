#include "engine/session/orbit_camera.hpp"
#include "engine/session/view_presets.hpp"

#include <gtest/gtest.h>

using fv::session::presetDirection;
using fv::session::presetView;
using fv::session::ViewPreset;

TEST(ViewPresets, AViewLooksAtItsTargetFromItsSideAsFarOffAsItWas) {
  const fv::scene::CameraView view{.eye = {1, 2, 3}, .target = {1, 2, -1}, .lens = {.focalLengthMm = 85.0f}};
  const auto                  right = presetView(view, ViewPreset::Right);
  EXPECT_EQ(right.target, view.target);
  EXPECT_FLOAT_EQ(glm::distance(right.eye, right.target), 4.0f);
  EXPECT_LT(glm::distance(right.eye, glm::vec3(5, 2, -1)), 1e-5f);
  EXPECT_EQ(right.lens, view.lens);
  EXPECT_LT(glm::distance(presetView(view, ViewPreset::Back).eye, glm::vec3(1, 2, -5)), 1e-5f);
  // one standing on its target steps back a metre
  const fv::scene::CameraView onIt{.eye = {0, 0, 0}, .target = {0, 0, 0}};
  EXPECT_FLOAT_EQ(glm::distance(presetView(onIt, ViewPreset::Front).eye, onIt.target), 1.0f);
}

TEST(ViewPresets, EveryDirectionIsAUnitAndATopViewLeansAHairToTheFront) {
  for(const ViewPreset preset : fv::session::kViewPresets)
    EXPECT_NEAR(glm::length(presetDirection(preset)), 1.0f, 1e-6f);
  EXPECT_GT(presetDirection(ViewPreset::Top).y, 0.999f);
  EXPECT_GT(presetDirection(ViewPreset::Top).z, 0.0f);
  EXPECT_LT(presetDirection(ViewPreset::Bottom).y, -0.999f);
  const glm::vec3 three = presetDirection(ViewPreset::ThreeQuarter);
  EXPECT_GT(three.x, 0.0f);
  EXPECT_GT(three.y, 0.0f);
  EXPECT_GT(three.z, three.x);
}

TEST(ViewPresets, TheOrbitCameraStandsWhereAPresetPutsIt) {
  fv::session::OrbitCamera camera;
  camera.setView(presetView({.eye = {0, 1, 4}, .target = {0, 1, 0}}, ViewPreset::Left));
  EXPECT_LT(glm::distance(camera.eye(), glm::vec3(-4, 1, 0)), 1e-4f);
  // a top view stops short of the pole, as a drag does, its target kept
  camera.setView(presetView({.eye = {0, 1, 4}, .target = {0, 1, 0}}, ViewPreset::Top));
  EXPECT_FLOAT_EQ(camera.pitch(), fv::session::OrbitCamera::kMaxPitch);
  EXPECT_EQ(camera.target(), glm::vec3(0, 1, 0));
}

TEST(ViewPresets, ATurntableTurnsAboutTheTargetInEqualStepsFromTheView) {
  const fv::scene::CameraView view{.eye = {0, 2, 3}, .target = {0, 1, 0}, .lens = {.focalLengthMm = 85.0f}};
  const auto                  views = fv::session::turntableViews(view, 4);
  ASSERT_EQ(views.size(), 4u);
  EXPECT_EQ(views[0], view);  // the first is the view itself
  // a quarter turn about +Y each, from +Z toward +X, as high and as far off
  EXPECT_LT(glm::distance(views[1].eye, glm::vec3(3, 2, 0)), 1e-5f);
  EXPECT_LT(glm::distance(views[2].eye, glm::vec3(0, 2, -3)), 1e-5f);
  EXPECT_LT(glm::distance(views[3].eye, glm::vec3(-3, 2, 0)), 1e-5f);
  for(const auto& turned : views) {
    EXPECT_EQ(turned.target, view.target);
    EXPECT_EQ(turned.lens, view.lens);
  }
  EXPECT_EQ(fv::session::turntableViews(view, 0).size(), 1u);  // at least one
}