#include "engine/daz/mesh.hpp"

#include <gtest/gtest.h>

using fv::daz::PolygonMesh;
using fv::daz::triangulate;
using fv::daz::UvSet;

namespace {
// Two quads side by side on the floor, sharing an edge (positions 1 and 4), in centimetres, each in
// a material group of its own:
//   0 - 1 - 2
//   |   |   |
//   3 - 4 - 5
PolygonMesh twoQuads() {
  PolygonMesh mesh;
  mesh.positions = {{0, 0, 0}, {100, 0, 0}, {200, 0, 0}, {0, 0, 100}, {100, 0, 100}, {200, 0, 100}};
  // wound so that the floor faces up
  mesh.corners      = {0, 3, 4, 1, 1, 4, 5, 2};
  mesh.polygonStart = {0, 4, 8};
  mesh.materialOf   = {0, 1};
  return mesh;
}
}  // namespace

TEST(DazMesh, APolygonIsFannedIntoTrianglesOfItsGroupInMetres) {
  const auto out = triangulate(twoQuads(), nullptr, 2, 0.01f);
  ASSERT_EQ(out.groups.size(), 2u);
  EXPECT_EQ(out.groups[0].size(), 6u);  // two triangles a quad
  EXPECT_EQ(out.groups[1].size(), 6u);
  EXPECT_EQ(out.vertices.positions.size(), 6u);  // no UVs: a vertex a position
  EXPECT_TRUE(out.vertices.texCoords.empty());
  EXPECT_FLOAT_EQ(out.vertices.positions[out.groups[1][2]].x, 2.0f);  // 200 cm
  for(const glm::vec3& n : out.vertices.normals)
    EXPECT_NEAR(n.y, 1.0f, 1e-6f);  // up, as wound
}

TEST(DazMesh, ASeamSplitsAPositionIntoAVertexForEachUvButItsNormalStaysOne) {
  PolygonMesh mesh    = twoQuads();
  mesh.positions[4].y = 50.0f;  // a ridge along the shared edge, so the two sides' normals differ
  UvSet uvs;
  uvs.uvs                             = {{0, 0}, {0.5f, 0}, {1, 0}, {0, 1}, {0.5f, 1}, {1, 1}, {0.9f, 0.9f}};
  uvs.atCorner[uint64_t(1) << 32 | 4] = 6;  // the second quad reads position 4 at a UV of its own
  const auto out                      = triangulate(mesh, &uvs, 2, 1.0f);
  EXPECT_EQ(out.vertices.positions.size(), 7u);
  std::vector<uint32_t> atFour;
  for(uint32_t v = 0; v < out.positionOf.size(); ++v)
    if(out.positionOf[v] == 4)
      atFour.push_back(v);
  ASSERT_EQ(atFour.size(), 2u);
  EXPECT_NE(out.vertices.texCoords[atFour[0]], out.vertices.texCoords[atFour[1]]);
  EXPECT_EQ(out.vertices.normals[atFour[0]], out.vertices.normals[atFour[1]]);  // no crease at the seam
}

TEST(DazMesh, AGroupPastTheNamedOnesAndASlivertPolygonAreLeftOut) {
  PolygonMesh mesh   = twoQuads();
  mesh.materialOf[1] = 7;
  mesh.corners.insert(mesh.corners.end(), {0, 1});  // a polygon of two corners
  mesh.polygonStart.push_back(10);
  mesh.materialOf.push_back(0);
  const auto out = triangulate(mesh, nullptr, 2, 1.0f);
  EXPECT_EQ(out.groups[0].size(), 6u);
  EXPECT_TRUE(out.groups[1].empty());
}
