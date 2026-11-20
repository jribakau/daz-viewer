#include "engine/scene/camera.hpp"

#include <gtest/gtest.h>

#include <cmath>

using fv::scene::CameraView;
using fv::scene::Framing;
using fv::scene::Lens;

TEST(Lens, ItsFilmSpansTheLongSideAsTheAppsFovForFrameHasIt) {
  // fv_view.cpp's fovForFrame: the long side's half tangent is 17.5 mm over the focal length
  const Lens lens{.focalLengthMm = 85.0f};
  EXPECT_NEAR(lens.tanHalf(1.5f).x, 17.5f / 85.0f, 1e-6f);  // landscape: across
  EXPECT_NEAR(lens.tanHalf(1.5f).y, 17.5f / 85.0f / 1.5f, 1e-6f);
  EXPECT_NEAR(lens.tanHalf(2.0f / 3.0f).y, 17.5f / 85.0f, 1e-6f);  // portrait: up and down
  EXPECT_NEAR(lens.tanHalf(2.0f / 3.0f).x, 17.5f / 85.0f * 2.0f / 3.0f, 1e-6f);
  EXPECT_NEAR(Lens{.focalLengthMm = 0.0f}.tanHalf(1.0f).y, 17.5f, 1e-5f);  // floored at 1 mm
  // without a frame, the view is the picture
  EXPECT_EQ(Framing{}.viewTanHalf(lens, 1.5f), lens.tanHalf(1.5f));
}

TEST(Framing, AFrameWidensTheViewToHoldItWithTheMarginAndSaysWhereItLies) {
  // a 2:3 portrait frame in a 3:2 landscape view: its height is the tighter fit
  const Lens    lens{.focalLengthMm = 85.0f};
  const Framing framing{.aspect = 2.0f / 3.0f};
  const float   frameY = 17.5f / 85.0f;
  EXPECT_NEAR(framing.viewTanHalf(lens, 1.5f).y, frameY * (1.0f + Framing::kMargin), 1e-6f);
  EXPECT_NEAR(framing.pictureTanHalf(lens, 1.5f).y, frameY, 1e-6f);
  EXPECT_NEAR(framing.pictureTanHalf(lens, 1.5f).x, frameY * 2.0f / 3.0f, 1e-6f);
  // the app's guideRect for the same: centred, the margin above and below, whatever the lens
  const glm::vec4 rect = framing.rect(1.5f);
  EXPECT_NEAR(rect.w, 1.0f / (1.0f + Framing::kMargin), 1e-6f);
  EXPECT_NEAR(rect.z, (2.0f / 3.0f) / 1.5f / (1.0f + Framing::kMargin), 1e-6f);
  EXPECT_NEAR(rect.x + rect.z * 0.5f, 0.5f, 1e-6f);
  EXPECT_NEAR(rect.y + rect.w * 0.5f, 0.5f, 1e-6f);
  EXPECT_EQ(Framing{}.rect(1.5f), glm::vec4(0.0f, 0.0f, 1.0f, 1.0f));  // no frame: the whole view
}

TEST(RayFrame, ItLooksAtTheTargetAndSpansTheFieldOfViewAndTheAspect) {
  const CameraView view{.eye = {3, 2, 5}, .target = {0, 1, 0}};
  const auto       frame = fv::scene::rayFrame(view, {}, 1920, 1080);
  EXPECT_EQ(frame.eye, view.eye);
  EXPECT_NEAR(glm::distance(frame.forward, glm::normalize(view.target - view.eye)), 0.0f, 1e-6f);
  EXPECT_NEAR(glm::dot(frame.forward, frame.right), 0.0f, 1e-5f);
  EXPECT_NEAR(glm::dot(frame.forward, frame.up), 0.0f, 1e-5f);
  EXPECT_NEAR(glm::length(frame.up), view.lens.tanHalf(1920.0f / 1080.0f).y, 1e-5f);
  EXPECT_NEAR(glm::length(frame.right) / glm::length(frame.up), 1920.0f / 1080.0f, 1e-4f);
  EXPECT_GT(frame.up.y, 0.0f);  // the image's up is the world's

  // straight down: no right of its own, +X stands in
  const auto down = fv::scene::rayFrame({.eye = {0, 5, 0}, .target = {0, 0, 0}}, {}, 100, 100);
  EXPECT_GT(down.right.x, 0.0f);
  EXPECT_NEAR(glm::dot(down.forward, down.up), 0.0f, 1e-5f);
}
