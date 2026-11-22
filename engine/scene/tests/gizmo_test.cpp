// The gizmo laid out across a picture: where its rings and arrows fall, and which handle a point is on
#include "engine/scene/gizmo.hpp"

#include <glm/glm.hpp>
#include <gtest/gtest.h>

#include <cmath>
#include <random>

using fv::scene::Gizmo;
using fv::scene::GizmoLine;
using fv::scene::RayFrame;

namespace {
constexpr glm::vec2 kSize(800.0f, 600.0f);

// A camera 4 m back along +Z, looking at the origin through a 40 mm lens
RayFrame frontCamera() {
  return fv::scene::rayFrame({.eye = glm::vec3(0.0f, 0.0f, 4.0f), .target = glm::vec3(0.0f)}, {}, 800, 600);
}

// A gizmo at the origin, a tenth of the picture's height across its rings' radius: rings about X, Y and
// Z, and an arrow along X
Gizmo gizmoAtOrigin() {
  Gizmo gizmo{.shown = true, .center = glm::vec3(0.0f), .radius = 0.1f, .width = 0.004f};
  gizmo.handles = {{.kind = Gizmo::Handle::Kind::Ring, .axis = {1, 0, 0}},
                   {.kind = Gizmo::Handle::Kind::Ring, .axis = {0, 1, 0}},
                   {.kind = Gizmo::Handle::Kind::Ring, .axis = {0, 0, 1}},
                   {.kind = Gizmo::Handle::Kind::Arrow, .axis = {1, 0, 0}}};
  return gizmo;
}
}  // namespace

TEST(SceneGizmo, APointIsWhereTheCamerasRayThroughItsPixelGoes) {
  const RayFrame ray = fv::scene::rayFrame({.eye = {1, 2, 3}, .target = {0, 1, -1}}, {}, 800, 600);
  std::mt19937   random(3);
  std::uniform_real_distribution<float> spread(-1.5f, 1.5f);
  for(int trial = 0; trial < 20; ++trial) {
    const glm::vec3 point(spread(random), 1.0f + spread(random), -1.0f + spread(random));
    const auto      pixel = fv::scene::projectToPicture(ray, kSize, point);
    ASSERT_TRUE(pixel);
    const glm::vec3 way = fv::scene::rayThrough(ray, kSize, *pixel);
    EXPECT_GT(glm::dot(way, glm::normalize(point - ray.eye)), 0.99999f);
  }
  // behind the eye: nowhere
  EXPECT_FALSE(fv::scene::projectToPicture(ray, kSize, ray.eye - ray.forward));
  // a share of the height at a point's distance spans that share of the picture's pixels
  const RayFrame  front  = frontCamera();
  const float     length = 0.25f * fv::scene::worldPerHeight(front, glm::vec3(0.0f));
  const glm::vec2 a      = *fv::scene::projectToPicture(front, kSize, glm::vec3(0.0f));
  const glm::vec2 b      = *fv::scene::projectToPicture(front, kSize, glm::vec3(0.0f, length, 0.0f));
  EXPECT_NEAR(glm::distance(a, b), 0.25f * kSize.y, 1e-2f);
  EXPECT_NEAR(a.x, 400.0f, 1e-3f);
  EXPECT_NEAR(a.y, 300.0f, 1e-3f);
  EXPECT_LT(b.y, a.y);  // up the picture
}

TEST(SceneGizmo, ARingsBasisLiesAcrossItsAxis) {
  for(const glm::vec3 axis : {glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1), glm::normalize(glm::vec3(1, 2, -3))}) {
    const auto [u, v] = fv::scene::ringBasis(axis);
    EXPECT_NEAR(glm::length(u), 1.0f, 1e-5f);
    EXPECT_NEAR(glm::length(v), 1.0f, 1e-5f);
    EXPECT_NEAR(glm::dot(u, axis), 0.0f, 1e-5f);
    EXPECT_NEAR(glm::distance(glm::cross(u, v), axis), 0.0f, 1e-5f);
  }
}

TEST(SceneGizmo, ItsRingsAndArrowsAreLinesAcrossThePicture) {
  const RayFrame               ray     = frontCamera();
  const Gizmo                  gizmo   = gizmoAtOrigin();
  const std::vector<GizmoLine> lines   = fv::scene::gizmoLines(gizmo, ray, kSize);
  size_t                       ring[3] = {}, behind[3] = {}, arrow = 0, dot = 0;
  for(const GizmoLine& line : lines) {
    if(line.part == GizmoLine::Part::Dot)
      ++dot;
    else if(line.handle == 3)
      ++arrow;
    else {
      ++ring[line.handle];
      behind[line.handle] += line.behind ? 1 : 0;
    }
  }
  for(int k = 0; k < 3; ++k)
    EXPECT_EQ(ring[k], Gizmo::kRingSegments);
  EXPECT_EQ(arrow, 3u);  // its shaft, and its head's two strokes
  EXPECT_GT(dot, 0u);
  // the ring facing the eye is all in front; the other two half behind
  EXPECT_EQ(behind[2], 0u);
  EXPECT_EQ(behind[0], Gizmo::kRingSegments / 2);
  EXPECT_EQ(behind[1], Gizmo::kRingSegments / 2);
  // the ring facing the eye is a circle a tenth of the picture's height about its centre
  for(const GizmoLine& line : lines)
    if(line.part == GizmoLine::Part::Handle && line.handle == 2)
      EXPECT_NEAR(glm::distance(line.from, glm::vec2(400.0f, 300.0f)), 60.0f, 0.1f);

  // a turn under way: its arc and spokes besides
  Gizmo turning = gizmo;
  turning.arc   = Gizmo::Arc{.ring = 2, .from = {0, -1, 0}, .angle = 1.0f};
  size_t arcs   = 0;
  for(const GizmoLine& line : fv::scene::gizmoLines(turning, ray, kSize))
    arcs += line.part == GizmoLine::Part::Arc ? 1 : 0;
  EXPECT_GT(arcs, 2u);
  // not shown, or behind the eye: nothing
  Gizmo hidden = gizmo;
  hidden.shown = false;
  EXPECT_TRUE(fv::scene::gizmoLines(hidden, ray, kSize).empty());
  Gizmo behindEye  = gizmo;
  behindEye.center = glm::vec3(0.0f, 0.0f, 6.0f);
  EXPECT_TRUE(fv::scene::gizmoLines(behindEye, ray, kSize).empty());
}

TEST(SceneGizmo, APointNearAHandleIsOnIt) {
  const RayFrame ray   = frontCamera();
  const Gizmo    gizmo = gizmoAtOrigin();
  // the ring facing the eye, 60 px from the centre; the arrow along +X, inside it
  EXPECT_EQ(fv::scene::gizmoHandleAt(gizmo, ray, kSize, {400.0f + 60.0f * 0.6f, 300.0f + 60.0f * 0.8f}, 8.0f), 2u);
  EXPECT_EQ(fv::scene::gizmoHandleAt(gizmo, ray, kSize, {430.0f, 303.0f}, 8.0f), 3u);
  EXPECT_FALSE(fv::scene::gizmoHandleAt(gizmo, ray, kSize, {700.0f, 100.0f}, 8.0f));
  // the ring about X, seen edge on: a line up the picture through the centre
  EXPECT_EQ(fv::scene::gizmoHandleAt(gizmo, ray, kSize, {401.0f, 330.0f}, 8.0f), 0u);
  EXPECT_NEAR(fv::scene::distanceToLine({1, 1}, {0, 0}, {2, 0}), 1.0f, 1e-6f);
  EXPECT_NEAR(fv::scene::distanceToLine({3, 0}, {0, 0}, {2, 0}), 1.0f, 1e-6f);
}

TEST(SceneGizmo, APlanesSquareIsDrawnBetweenItsAxesAndTakesAPressInsideIt) {
  const RayFrame ray = frontCamera();
  // the XY plane faces the eye: a square up and right of the centre, between 0.3 and 0.47 of the
  // rings' 60 px radius
  Gizmo gizmo{.shown = true, .center = glm::vec3(0.0f), .radius = 0.1f, .width = 0.004f};
  gizmo.handles = {{.kind = Gizmo::Handle::Kind::Plane, .axis = {1, 0, 0}, .across = {0, 1, 0}}};
  size_t sides  = 0;
  for(const GizmoLine& line : fv::scene::gizmoLines(gizmo, ray, kSize))
    if(line.part == GizmoLine::Part::Handle) {
      ++sides;
      for(const glm::vec2 end : {line.from, line.to}) {
        EXPECT_GT(end.x, 400.0f + 60.0f * 0.29f);
        EXPECT_LT(end.x, 400.0f + 60.0f * 0.48f);
        EXPECT_LT(end.y, 300.0f - 60.0f * 0.29f);  // up the picture
      }
    }
  EXPECT_EQ(sides, 4u);
  // its middle takes a press, well inside its sides; past it, nothing
  const float middle = 60.0f * Gizmo::kPlaneOffset;
  EXPECT_EQ(fv::scene::gizmoHandleAt(gizmo, ray, kSize, {400.0f + middle, 300.0f - middle}, 2.0f), 0u);
  EXPECT_FALSE(fv::scene::gizmoHandleAt(gizmo, ray, kSize, {400.0f - middle, 300.0f - middle}, 2.0f));
}
