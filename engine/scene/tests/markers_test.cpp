// Cameras' and lights' markers laid out across a picture, and which one a click near it picks
#include "engine/scene/markers.hpp"

#include "engine/scene/gizmo.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>

using fv::scene::Marker;
using fv::scene::RayFrame;

namespace {
constexpr glm::vec2 kSize(800.0f, 600.0f);

// A camera 4 m back along +Z, looking at the origin
RayFrame frontCamera() {
  return fv::scene::rayFrame({.eye = glm::vec3(0.0f, 0.0f, 4.0f), .target = glm::vec3(0.0f)}, {}, 800, 600);
}

// The lines of the one marker `marker`
std::vector<fv::scene::MarkerLine> linesOf(const Marker& marker, const RayFrame& ray = frontCamera()) {
  return fv::scene::markerLines(std::span(&marker, 1), ray, kSize);
}
}  // namespace

TEST(SceneMarkers, EachKindIsDrawnAsTheOldRenderersHelperWas) {
  // a camera: four edges to its picture's corners, the picture's four, and the up triangle's three
  EXPECT_EQ(linesOf({.kind = Marker::Kind::Camera, .prop = 1, .aspect = 1.5f}).size(), 11u);
  // a point light: three arms and four diagonals
  EXPECT_EQ(linesOf({.kind = Marker::Kind::PointLight, .prop = 1}).size(), 7u);
  // a spot: its rim's 24 lines and four spokes
  EXPECT_EQ(linesOf({.kind = Marker::Kind::SpotLight, .prop = 1, .cone = 0.5f}).size(), 28u);
  // a directional light: its shaft, four strokes of its head and its ring's 16
  EXPECT_EQ(linesOf({.kind = Marker::Kind::DirectionalLight, .prop = 1}).size(), 21u);
}

TEST(SceneMarkers, AMarkerKeepsItsSizeOnTheScreen) {
  const auto span = [](const std::vector<fv::scene::MarkerLine>& lines) {
    float lo = 1e9f, hi = -1e9f;
    for(const auto& line : lines) {
      lo = std::min({lo, line.from.x, line.to.x});
      hi = std::max({hi, line.from.x, line.to.x});
    }
    return hi - lo;
  };
  const glm::mat4 near = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 2.0f));
  const glm::mat4 far  = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -6.0f));
  const float     a    = span(linesOf({.kind = Marker::Kind::PointLight, .toWorld = near}));
  const float     b    = span(linesOf({.kind = Marker::Kind::PointLight, .toWorld = far}));
  EXPECT_GT(a, 10.0f);
  EXPECT_NEAR(a, b, a * 0.05f);
  // within its bounds: one in the eye's face is no smaller than kLeastSize
  EXPECT_FLOAT_EQ(fv::scene::markerSize({}, glm::vec3(0.0f, 0.0f, 0.1f)), Marker::kLeastSize);
}

TEST(SceneMarkers, ALineThroughTheEyesPlaneIsCutThere) {
  // a directional light beside the eye, shining back past it: its shaft crosses the eye's plane
  const glm::mat4 behind = glm::translate(glm::mat4(1.0f), glm::vec3(0.5f, 0.0f, 3.95f))
                           * glm::rotate(glm::mat4(1.0f), glm::radians(180.0f), glm::vec3(0.0f, 1.0f, 0.0f));
  for(const auto& line : linesOf({.kind = Marker::Kind::DirectionalLight, .toWorld = behind}))
    for(const glm::vec2& end : {line.from, line.to}) {
      EXPECT_TRUE(std::isfinite(end.x) && std::isfinite(end.y));
    }
  // one wholly behind the eye draws nothing
  const glm::mat4 back = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 9.0f));
  EXPECT_TRUE(linesOf({.kind = Marker::Kind::PointLight, .toWorld = back}).empty());
}

TEST(SceneMarkers, AClickNearAnAnchorPicksItsPropTheNearestFirst) {
  const RayFrame            ray     = frontCamera();
  const std::vector<Marker> markers = {
      {.kind = Marker::Kind::PointLight, .prop = 7, .toWorld = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f))},
      {.kind = Marker::Kind::Camera, .prop = 9, .toWorld = glm::translate(glm::mat4(1.0f), glm::vec3(0.02f, 0.0f, 0.0f))},
  };
  const glm::vec2 centre = kSize * 0.5f;
  EXPECT_EQ(fv::scene::markerAt(markers, ray, kSize, centre, Marker::kPickReach), 7u);
  const glm::vec2 camera = *fv::scene::projectToPicture(ray, kSize, glm::vec3(0.02f, 0.0f, 0.0f));
  EXPECT_EQ(fv::scene::markerAt(markers, ray, kSize, camera + glm::vec2(0.5f, 0.0f), Marker::kPickReach), 9u);
  EXPECT_FALSE(fv::scene::markerAt(markers, ray, kSize, centre + glm::vec2(40.0f, 0.0f), Marker::kPickReach));
}

TEST(SceneMarkers, AHundredMarkersAreLaidOutInAFractionOfAFrame) {
  const RayFrame      ray = frontCamera();
  std::vector<Marker> markers;
  for(int i = 0; i < 100; ++i)
    markers.push_back({.kind = Marker::Kind(i % 4),
                       .prop = uint32_t(i + 1),
                       .toWorld = glm::translate(glm::mat4(1.0f), glm::vec3(float(i % 10) - 5.0f, float(i / 10) * 0.3f, -2.0f)),
                       .aspect = 1.5f,
                       .cone   = 0.5f});
  constexpr int kRuns = 100;
  size_t        lines = 0;
  const auto    start = std::chrono::steady_clock::now();
  for(int run = 0; run < kRuns; ++run)
    lines += fv::scene::markerLines(markers, ray, kSize).size();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / kRuns;
  std::printf("[ measure ] 100 markers (%zu lines) laid out in %.3f ms\n", lines / kRuns, ms);
  EXPECT_GT(lines, 0u);
  EXPECT_LT(ms, 2.0);  // a frame's: the render thread lays them out each frame
}
