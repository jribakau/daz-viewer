// The gizmo's lines as the GPU draws them: how much of a pixel a line covers, and the order and look of
// what it is drawn as
#include "engine/render/gizmo_pass.hpp"
#include "engine/render/shaders/gizmo.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <gtest/gtest.h>

#include <algorithm>

using fv::render::shaderio::gizmoCover;
using fv::render::shaderio::GizmoLineGpu;
using fv::render::shaderio::kGizmoMostLines;
using fv::scene::Gizmo;

TEST(RenderGizmo, ALineCoversThePixelsWithinItsHalfWidthAndFadesPastThem) {
  const glm::vec2 a(10.0f, 10.0f), b(30.0f, 10.0f);
  EXPECT_FLOAT_EQ(gizmoCover({20.0f, 10.0f}, a, b, 1.0f), 1.0f);
  EXPECT_FLOAT_EQ(gizmoCover({20.0f, 11.5f}, a, b, 1.0f), 0.0f);  // half a pixel past its edge
  EXPECT_FLOAT_EQ(gizmoCover({20.0f, 11.25f}, a, b, 1.0f), 0.25f);
  EXPECT_FLOAT_EQ(gizmoCover({8.0f, 10.0f}, a, b, 1.0f), 0.0f);  // past its end, by its end's distance
  EXPECT_FLOAT_EQ(gizmoCover({5.0f, 5.0f}, a, a, 1.0f), 0.0f);   // a point of a line
  EXPECT_FLOAT_EQ(gizmoCover({10.0f, 10.5f}, a, a, 1.0f), 1.0f);
}

TEST(RenderGizmo, ItsLinesAreDrawnFarSideFirstAndTheLitHandleAndTheTurnOnTop) {
  const fv::scene::RayFrame ray =
      fv::scene::rayFrame({.eye = glm::vec3(0.0f, 0.0f, 4.0f), .target = glm::vec3(0.0f)}, {}, 800, 600);
  Gizmo gizmo{.shown = true, .center = glm::vec3(0.0f), .radius = 0.1f, .width = 0.005f};
  gizmo.handles = {{.kind = Gizmo::Handle::Kind::Ring, .axis = {1, 0, 0}, .color = {1, 0, 0}},
                   {.kind = Gizmo::Handle::Kind::Ring, .axis = {0, 0, 1}, .color = {0, 0, 1}, .lit = true}};
  gizmo.arc     = Gizmo::Arc{.ring = 1, .from = {0, -1, 0}, .angle = 0.5f};
  const std::vector<GizmoLineGpu> lines   = fv::render::gizmoLinesGpu(gizmo, ray, {800, 600});
  const float                     half    = 0.005f * 600.0f * 0.5f;
  int                             layer   = 0;  // far side, near handles, the lit one, the turn, the dot
  int                             farSide = 0;
  for(const GizmoLineGpu& line : lines) {
    int now = layer;
    if(line.color.w < 0.5f)
      now = 0;
    else if(glm::vec3(line.color) == glm::vec3(1, 0, 0))
      now = 1;
    else if(line.halfWidth > half && line.color.z > line.color.x)
      now = 2;
    else if(line.color.w < 1.0f)
      now = 3;
    else
      now = 4;
    EXPECT_GE(now, layer) << "a line drawn before one it lies under";
    layer = now;
    farSide += now == 0 ? 1 : 0;
  }
  EXPECT_EQ(farSide, int(Gizmo::kRingSegments / 2));  // the edge-on ring's far half, fainter
  EXPECT_EQ(layer, 4);                                // the dot last
  // the lit ring brighter and wider than its colour
  const auto lit = std::ranges::find_if(lines, [&](const GizmoLineGpu& line) {
    return line.halfWidth > half && line.color.z > line.color.x;
  });
  ASSERT_NE(lit, lines.end());
  EXPECT_GT(lit->color.x, 0.0f);
  EXPECT_LE(lines.size(), size_t(kGizmoMostLines));
  // not shown: nothing
  gizmo.shown = false;
  EXPECT_TRUE(fv::render::gizmoLinesGpu(gizmo, ray, {800, 600}).empty());
}

TEST(RenderGizmo, EachMarkerIsARunOfItsLinesOverItsOwnPixels) {
  const fv::scene::RayFrame ray =
      fv::scene::rayFrame({.eye = glm::vec3(0.0f, 0.0f, 4.0f), .target = glm::vec3(0.0f)}, {}, 800, 600);
  using fv::scene::Marker;
  const glm::vec4           red(1, 0, 0, 1), blue(0, 0, 1, 1);
  const std::vector<Marker> markers = {
      {.kind = Marker::Kind::PointLight, .prop = 1, .toWorld = glm::mat4(1.0f), .color = red},
      // off the picture, to the side: nothing to draw
      {.kind = Marker::Kind::PointLight, .prop = 2, .toWorld = glm::translate(glm::mat4(1.0f), glm::vec3(40, 0, 0))},
      {.kind = Marker::Kind::Camera, .prop = 3, .toWorld = glm::translate(glm::mat4(1.0f), glm::vec3(1, 0, 0)), .color = blue, .aspect = 1.5f},
  };
  std::vector<GizmoLineGpu> lines;
  const auto                runs = fv::render::markerRunsGpu(markers, ray, {800, 600}, lines);
  ASSERT_EQ(runs.size(), 2u);
  EXPECT_EQ(runs[0].first, 0u);
  EXPECT_EQ(runs[0].count, 7u);
  EXPECT_EQ(runs[1].count, 11u);
  EXPECT_EQ(lines[runs[0].first].color, red);
  EXPECT_EQ(lines[runs[1].first].color, blue);
  // each over its own pixels: the light's about the picture's centre, the camera's to its right
  EXPECT_LT(runs[0].origin.x, 400u);
  EXPECT_GT(runs[0].end.x, 400u);
  EXPECT_GE(runs[1].origin.x, runs[0].end.x - 2u);
  for(const auto& run : runs)
    EXPECT_LE(run.end.x - run.origin.x, 200u);
}
