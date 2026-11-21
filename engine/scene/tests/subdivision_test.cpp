#include "engine/scene/model.hpp"
#include "engine/scene/subdivision.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>

using fv::scene::Subdivision;

namespace {
// A triangle's cage refined once by hand: its corners kept, the middle of its first edge added; that
// middle moved by detail in the frame of the triangle's first corner
Subdivision triangleRefined() {
  Subdivision s;
  s.cageCount = 3;
  s.levels.push_back({.rowStart = {0, 1, 2, 3, 5}, .column = {0, 1, 2, 0, 1}, .weight = {1, 1, 1, 0.5f, 0.5f}});
  s.frames = {{0, 1, 2, 0, 2}};
  s.detail.push_back({.vertex = {3}, .frame = {0}, .offset = {glm::vec3(0, 2, 3)}});
  s.quads    = {{0, 3, 1, 2}};
  s.vertexOf = {0, 3, 1, 2};
  return s;
}
}  // namespace

TEST(SceneSubdivision, DetailIsAddedInTheFrameOfTheCagesFaceAndTurnsWithIt) {
  const Subdivision s = triangleRefined();
  EXPECT_EQ(s.firstProblem(), "");
  // the triangle flat, its normal up: x along the edge to the corner before (toward -z), so the
  // offset's 2 along the normal goes up and its 3 along -y toward +x
  const std::vector<glm::vec3> cage = {{0, 0, 0}, {1, 0, 0}, {0, 0, -1}};
  const auto                   flat = fv::scene::refine(s, cage);
  ASSERT_EQ(flat.positions.size(), 4u);
  EXPECT_LT(glm::distance(flat.positions[1], glm::vec3(3.5f, 2, 0)), 1e-5f);
  EXPECT_LT(glm::distance(flat.positions[0], glm::vec3(0, 0, 0)), 1e-5f);
  // the cage turned a quarter about z: the detail turns with it, and twice the size where the world is
  const glm::mat3        turn = glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(0, 0, 1)));
  std::vector<glm::vec3> turned;
  for(const glm::vec3& p : cage)
    turned.push_back(turn * p);
  const auto again = fv::scene::refine(s, turned, 2.0f);
  EXPECT_LT(glm::distance(again.positions[1], turn * glm::vec3(0.5f, 0, 0) + turn * glm::vec3(6, 4, 0)), 1e-5f);
}

TEST(SceneSubdivision, AModelsSubdividedSetIsRefinedOncePosedAndItsPartsIndexWhatIsDrawn) {
  fv::scene::Model model;
  model.nodes.push_back({.name = "root"});
  model.materials.push_back({});
  auto s = std::make_shared<Subdivision>(triangleRefined());
  s->detail.clear();
  model.vertices.push_back({.vertices = {.positions = {{0, 0, 0}, {1, 0, 0}, {0, 0, -1}}}, .subdivision = s});
  model.parts.push_back({.vertices = 0, .indices = {0, 1, 2, 0, 2, 3}, .material = 0});
  model.placements.push_back({.part = 0, .node = 0});
  EXPECT_EQ(model.firstProblem(), "");
  fv::scene::RenderScene scene;
  fv::scene::flatten(model, {}, glm::mat4(1.0f), scene);
  ASSERT_EQ(scene.vertices.size(), 1u);
  ASSERT_EQ(scene.vertices[0].positions.size(), 4u);
  EXPECT_LT(glm::distance(scene.vertices[0].positions[1], glm::vec3(0.5f, 0, 0)), 1e-5f);
  // its normals from its one quad, which lies flat
  EXPECT_LT(glm::distance(scene.vertices[0].normals[0], glm::vec3(0, 1, 0)), 1e-5f);
  EXPECT_EQ(scene.firstProblem(), "");

  // a part indexing past what is drawn, and a refinement reading past its cage, are problems
  model.parts[0].indices.push_back(4);
  EXPECT_NE(model.firstProblem(), "");
  model.parts[0].indices.pop_back();
  s->levels[0].column[0] = 9;
  EXPECT_NE(model.firstProblem(), "");
}
