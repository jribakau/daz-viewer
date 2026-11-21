#include "engine/daz/dhdm.hpp"
#include "engine/daz/subdivide.hpp"

#include <gtest/gtest.h>

#include <cstring>

using fv::daz::PolygonMesh;
using fv::daz::subdivide;

namespace {
// The unit square, a quad in the xy plane, corners counter-clockwise from the origin
PolygonMesh square() {
  return {.positions = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}}, .polygonStart = {0, 4}, .corners = {0, 1, 2, 3}, .materialOf = {0}};
}

// A cube from -1 to 1, its six faces outward
PolygonMesh cube() {
  PolygonMesh m;
  for(int i = 0; i < 8; ++i)
    m.positions.emplace_back(i & 1 ? 1 : -1, i & 2 ? 1 : -1, i & 4 ? 1 : -1);
  const uint32_t faces[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
  for(const auto& face : faces) {
    m.polygonStart.push_back(uint32_t(m.corners.size()));
    m.corners.insert(m.corners.end(), std::begin(face), std::end(face));
    m.materialOf.push_back(0);
  }
  m.polygonStart.push_back(uint32_t(m.corners.size()));
  return m;
}

std::vector<glm::vec3> finest(const fv::scene::Subdivision&       s,
                              const std::vector<glm::vec3>&       cage,
                              const fv::scene::SubdivisionDetail* detail = nullptr) {
  // the drawn vertices back at the finest level's numbering
  const auto             drawn = fv::scene::refine(s, cage, detail);
  std::vector<glm::vec3> out(s.finestCount());
  for(size_t i = 0; i < s.vertexOf.size(); ++i)
    out[s.vertexOf[i]] = drawn.positions[i];
  return out;
}

template <class T>
void put(std::vector<std::byte>& bytes, T value) {
  const auto at = bytes.size();
  bytes.resize(at + sizeof(T));
  std::memcpy(bytes.data() + at, &value, sizeof(T));
}
}  // namespace

TEST(DazSubdivide, ASquaresBoundaryStaysSharpAndItsVerticesAreNumberedAsOpenSubdivNumbersThem) {
  const PolygonMesh mesh = square();
  const auto        once = subdivide(mesh, nullptr, 1, 1);
  ASSERT_EQ(once.subdivision->firstProblem(), "");
  // the corners' children, the face's, then the edges' (in the order the face meets them)
  const std::vector<glm::vec3> at = finest(*once.subdivision, mesh.positions);
  ASSERT_EQ(at.size(), 9u);
  const std::vector<glm::vec3> expected = {{0.125f, 0.125f, 0}, {0.875f, 0.125f, 0}, {0.875f, 0.875f, 0},
                                           {0.125f, 0.875f, 0}, {0.5f, 0.5f, 0},     {0.5f, 0, 0},
                                           {1, 0.5f, 0},        {0.5f, 1, 0},        {0, 0.5f, 0}};
  for(size_t v = 0; v < at.size(); ++v)
    EXPECT_LT(glm::distance(at[v], expected[v]), 1e-6f) << v;
  // a quad a corner, child j holding the corner at its own corner j: the corner, the edge after it,
  // the middle, the edge before, turned so
  ASSERT_EQ(once.subdivision->quads.size(), 4u);
  EXPECT_EQ(once.subdivision->quads[0], glm::uvec4(0, 5, 4, 8));
  EXPECT_EQ(once.subdivision->quads[2], glm::uvec4(4, 6, 2, 7));
  EXPECT_EQ(once.groups[0].size(), 4u * 6);
}

TEST(DazSubdivide, ACubeRoundsAsCatmullClarkRoundsIt) {
  const PolygonMesh mesh  = cube();
  const auto        twice = subdivide(mesh, nullptr, 1, 2);
  ASSERT_EQ(twice.subdivision->firstProblem(), "");
  EXPECT_EQ(twice.subdivision->levels[0].rows(), 26u);  // 8 corners, 6 faces, 12 edges
  EXPECT_EQ(twice.subdivision->finestCount(), 98u);
  EXPECT_EQ(twice.subdivision->quads.size(), 96u);
  // a corner of three faces: a third of itself, a ninth of its neighbours and of its faces' middles
  const auto once = subdivide(mesh, nullptr, 1, 1);
  const auto at   = finest(*once.subdivision, mesh.positions);
  EXPECT_LT(glm::distance(at[7], glm::vec3(5.0f / 9.0f)), 1e-6f);
}

TEST(DazSubdivide, ItsUvsStayAtTheirCornersAndAreSplitAlongASeam) {
  // the square's UVs as its positions: the boundary's corners keep theirs, where the positions move in
  PolygonMesh    mesh = square();
  fv::daz::UvSet uvs{.uvs = {{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
  const auto     once = subdivide(mesh, &uvs, 1, 1);
  const auto&    s    = *once.subdivision;
  ASSERT_EQ(s.texCoords.size(), s.vertexOf.size());
  for(size_t i = 0; i < s.vertexOf.size(); ++i)
    if(s.vertexOf[i] == 0)
      EXPECT_EQ(s.texCoords[i], glm::vec2(0, 0));

  // two squares side by side whose UVs part along the edge they share: that edge's vertices are drawn
  // twice, a UV each
  PolygonMesh    two{.positions    = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {2, 0, 0}, {2, 1, 0}},
                     .polygonStart = {0, 4, 8},
                     .corners      = {0, 1, 2, 3, 1, 4, 5, 2},
                     .materialOf   = {0, 0}};
  fv::daz::UvSet apart{.uvs = {{0, 0}, {0.4f, 0}, {0.4f, 1}, {0, 1}, {1, 0}, {1, 1}, {0.6f, 0}, {0.6f, 1}}};
  apart.atCorner   = {{uint64_t(1) << 32 | 1, 6}, {uint64_t(1) << 32 | 2, 7}};
  const auto split = subdivide(two, &apart, 1, 1);
  EXPECT_GT(split.subdivision->vertexOf.size(), split.subdivision->finestCount());
}

TEST(DazSubdivide, AnHdMorphsDetailLandsOnTheVertexItsFaceAndCornerName) {
  // one level, one face, one edit: the face's descendant 2 (the child at its corner 2), its corner 1,
  // moved (1, 2, 3)
  std::vector<std::byte> bytes;
  for(const uint32_t v : {0xd0d0d0d0u, 1u, 0x3f800000u, 1u})
    put(bytes, v);
  std::vector<std::byte> level;
  put(level, 0u);  // the face
  put(level, 1u);  // its edits
  put(level, 1.0f);
  put(level, uint8_t((2 << 6) | (1 << 4)));  // the index's high byte: the descendant, then the corner
  put(level, uint8_t(0x20));
  put(level, 2.0f);
  put(level, 3.0f);
  for(const uint32_t v : {1u, 1u, 1u, uint32_t(level.size())})
    put(bytes, v);
  bytes.insert(bytes.end(), level.begin(), level.end());
  const auto morph = fv::daz::readDhdm(bytes, 4);
  ASSERT_TRUE(morph) << morph.error();
  ASSERT_EQ(morph->levels.size(), 1u);
  ASSERT_EQ(morph->levels[0].size(), 1u);
  EXPECT_EQ(morph->levels[0][0].sub, 2u);
  EXPECT_EQ(morph->levels[0][0].corner, 1u);
  EXPECT_FALSE(fv::daz::readDhdm(std::span(bytes).first(bytes.size() - 2), 4));
  // a level that claims more edits than its bytes hold ends inside them, rather than asking for room
  // for all it claims
  std::vector<std::byte> claims(bytes.begin(), bytes.begin() + 16);
  for(const uint32_t v : {1u, 1u, 0xffffffffu, uint32_t(level.size())})
    put(claims, v);
  claims.insert(claims.end(), level.begin(), level.end());
  const auto claimed = fv::daz::readDhdm(claims, 4);
  ASSERT_FALSE(claimed);
  EXPECT_NE(claimed.error().find("ends inside"), std::string::npos) << claimed.error();

  const PolygonMesh            mesh = square();
  auto                         once = subdivide(mesh, nullptr, 1, 1);
  fv::scene::SubdivisionDetail detail;
  EXPECT_EQ(fv::daz::addDetail(detail, *once.subdivision, mesh, *morph, 1.0f), 0u);
  EXPECT_EQ(detail.firstProblem(*once.subdivision), "");
  // child 2's corner 1, the middle of the edge from corner 1 to 2, moved in corner 2's frame: x toward
  // corner 1 (-y), n the face's (+z), -y toward -x
  const auto at = finest(*once.subdivision, mesh.positions, &detail);
  EXPECT_LT(glm::distance(at[6], glm::vec3(1, 0.5f, 0) + glm::vec3(-3, -1, 2)), 1e-5f);
}
