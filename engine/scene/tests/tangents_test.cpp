#include "engine/scene/tangents.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cmath>

using fv::scene::anyTangent;
using fv::scene::tangentsOf;
using fv::scene::Vertices;

namespace {
// A unit square in the xy-plane facing +z, its texture coordinates `u` and `v` along x and y each
// (+1 or -1), as two triangles
Vertices square(float u, float v) {
  Vertices square;
  square.positions = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
  square.normals.assign(4, {0, 0, 1});
  for(const glm::vec3& p : square.positions)
    square.texCoords.emplace_back(u * p.x, v * p.y);
  return square;
}

constexpr std::array<uint32_t, 6> kSquare = {0, 1, 2, 0, 2, 3};

void expectNear(const glm::vec4& actual, const glm::vec4& expected) {
  for(glm::length_t c = 0; c < 4; ++c)
    EXPECT_NEAR(actual[c], expected[c], 1e-5f) << "component " << c;
}
}  // namespace

// glTF's v runs down its image and a normal map's green up it: the bitangent is where v falls

TEST(Tangents, RunAlongTextureUWithTheBitangentWhereVFalls) {
  const std::span<const uint32_t> list = kSquare;
  const auto                      out  = tangentsOf(square(1, 1), std::span(&list, 1));
  ASSERT_EQ(out.size(), 4u);
  for(const glm::vec4& t : out)
    expectNear(t, {1, 0, 0, -1});  // v falls along -y, and cross(+z, +x) is +y
}

TEST(Tangents, AMirroredTextureTurnsTheirHandedness) {
  const std::span<const uint32_t> list = kSquare;
  for(const glm::vec4& t : tangentsOf(square(-1, 1), std::span(&list, 1)))
    expectNear(t, {-1, 0, 0, 1});  // u grows along -x; cross(+z, -x) is -y, where v falls
}

TEST(Tangents, StandAcrossTheNormalWhereItLeans) {
  Vertices leaning = square(1, 1);
  leaning.normals.assign(4, glm::normalize(glm::vec3(1, 0, 1)));
  const std::span<const uint32_t> list = kSquare;
  for(const glm::vec4& t : tangentsOf(leaning, std::span(&list, 1))) {
    EXPECT_NEAR(glm::dot(glm::vec3(t), leaning.normals[0]), 0.0f, 1e-5f);
    EXPECT_NEAR(glm::length(glm::vec3(t)), 1.0f, 1e-5f);
  }
}

TEST(Tangents, OnlyTheListedTrianglesCount) {
  // the first triangle alone: vertex 3, which only the second has, takes a tangent of its own
  const std::array<uint32_t, 3>   first = {0, 1, 2};
  const std::span<const uint32_t> list  = first;
  const auto                      out   = tangentsOf(square(-1, 1), std::span(&list, 1));
  expectNear(out[0], {-1, 0, 0, 1});
  expectNear(out[3], anyTangent({0, 0, 1}));
  EXPECT_EQ(out[3].w, 1.0f);
}

TEST(Tangents, NeedNormalsAndTextureCoordinatesAndSkipIndicesPastTheSet) {
  Vertices bare = square(1, 1);
  bare.texCoords.clear();
  const std::span<const uint32_t> list = kSquare;
  EXPECT_TRUE(tangentsOf(bare, std::span(&list, 1)).empty());

  const std::array<uint32_t, 6>   past     = {0, 1, 2, 0, 2, 9};
  const std::span<const uint32_t> pastList = past;
  EXPECT_EQ(tangentsOf(square(1, 1), std::span(&pastList, 1)).size(), 4u);
}

TEST(Tangents, AnyTangentIsAUnitDirectionAcrossItsNormal) {
  for(const glm::vec3 n : {glm::vec3(0, 0, 1), glm::vec3(0, 0, -1), glm::normalize(glm::vec3(1, 2, 3)), glm::vec3(0, 1, 0)}) {
    const glm::vec4 t = anyTangent(n);
    EXPECT_NEAR(glm::dot(glm::vec3(t), n), 0.0f, 1e-5f) << n.x << " " << n.y << " " << n.z;
    EXPECT_NEAR(glm::length(glm::vec3(t)), 1.0f, 1e-5f);
    EXPECT_EQ(t.w, 1.0f);
  }
}
