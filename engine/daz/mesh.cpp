#include "engine/daz/mesh.hpp"

namespace fv::daz {

namespace {
// The fewest corners a polygon has to make a triangle
constexpr size_t kTriangle = 3;
}  // namespace

TriangleMesh triangulate(const PolygonMesh& mesh, const UvSet* uvs, size_t groups, float scale) {
  TriangleMesh out;
  out.groups.resize(groups);

  // each position's normal: its polygons' fans' cross products, which are twice their areas
  std::vector<glm::vec3> normals(mesh.positions.size(), glm::vec3(0.0f));
  for(size_t p = 0; p < mesh.polygonCount(); ++p) {
    const uint32_t first = mesh.polygonStart[p], end = mesh.polygonStart[p + 1];
    if(end - first < kTriangle)
      continue;
    const glm::vec3 a = mesh.positions[mesh.corners[first]];
    glm::vec3       area(0.0f);
    for(uint32_t c = first + 1; c + 1 < end; ++c)
      area += glm::cross(mesh.positions[mesh.corners[c]] - a, mesh.positions[mesh.corners[c + 1]] - a);
    for(uint32_t c = first; c < end; ++c)
      normals[mesh.corners[c]] += area;
  }

  // a vertex for each position and UV the polygons use together
  std::unordered_map<uint64_t, uint32_t> vertexOf;
  const auto                             vertex = [&](uint32_t polygon, uint32_t position) {
    const uint32_t uv         = uvs ? uvs->of(polygon, position) : 0;
    const uint64_t key        = uint64_t(position) << 32 | uv;
    const auto [found, added] = vertexOf.try_emplace(key, uint32_t(out.positionOf.size()));
    if(added) {
      out.positionOf.push_back(position);
      out.vertices.positions.push_back(mesh.positions[position] * scale);
      const glm::vec3 n = normals[position];
      out.vertices.normals.push_back(glm::dot(n, n) > 0.0f ? glm::normalize(n) : glm::vec3(0.0f, 1.0f, 0.0f));
      if(uvs)
        out.vertices.texCoords.push_back(uv < uvs->uvs.size() ? uvs->uvs[uv] : glm::vec2(0.0f));
    }
    return found->second;
  };

  for(size_t p = 0; p < mesh.polygonCount(); ++p) {
    const uint32_t first = mesh.polygonStart[p], end = mesh.polygonStart[p + 1];
    const uint32_t group = mesh.materialOf[p];
    if(end - first < kTriangle || group >= groups)
      continue;
    const uint32_t a = vertex(uint32_t(p), mesh.corners[first]);
    for(uint32_t c = first + 1; c + 1 < end; ++c) {
      std::vector<uint32_t>& indices = out.groups[group];
      indices.push_back(a);
      indices.push_back(vertex(uint32_t(p), mesh.corners[c]));
      indices.push_back(vertex(uint32_t(p), mesh.corners[c + 1]));
    }
  }
  return out;
}

}  // namespace fv::daz
