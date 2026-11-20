#include "engine/scene/tangents.hpp"

#include <cmath>
#include <limits>

namespace fv::scene {

namespace {
// Max's orthonormal basis (jcgt.org/published/0006/01/02, nvshaders' orthonormalBasis): where the
// normal's z is below this its formula divides by nearly 0, and the basis is taken whole instead
constexpr float kBasisSingularity = -0.99998796f;
// The least a vertex's summed tangent can keep across its normal and still count, squared: below it
// its triangles' texture directions cancelled out, or it had none, and anyTangent stands in
constexpr float kMinTangentLength2 = std::numeric_limits<float>::min();
}  // namespace

glm::vec4 anyTangent(const glm::vec3& normal) {
  if(normal.z < kBasisSingularity)
    return {0.0f, -1.0f, 0.0f, 1.0f};
  const float a = 1.0f / (1.0f + normal.z);
  return {1.0f - normal.x * normal.x * a, -normal.x * normal.y * a, -normal.x, 1.0f};
}

std::vector<glm::vec4> tangentsOf(const Vertices& vertices, std::span<const std::span<const uint32_t>> lists) {
  const std::vector<glm::vec3>& positions = vertices.positions;
  const std::vector<glm::vec3>& normals   = vertices.normals;
  const std::vector<glm::vec2>& uvs       = vertices.texCoords;
  const size_t                  count     = positions.size();
  if(normals.size() != count || uvs.size() != count)
    return {};

  // each triangle's tangent along u, added to its corners' (corner by corner: a vertex a triangle
  // uses twice takes it twice); each vertex keeps the handedness of the last triangle met
  std::vector<glm::vec4> tangents(count, glm::vec4(0.0f));
  for(const std::span<const uint32_t> indices : lists)
    for(size_t t = 0; t + 2 < indices.size(); t += 3) {
      const uint32_t i0 = indices[t], i1 = indices[t + 1], i2 = indices[t + 2];
      if(i0 >= count || i1 >= count || i2 >= count)
        continue;
      const glm::vec3 edge1 = positions[i1] - positions[i0], edge2 = positions[i2] - positions[i0];
      const glm::vec2 duv1 = uvs[i1] - uvs[i0], duv2 = uvs[i2] - uvs[i0];
      const float     area = duv1.x * duv2.y - duv2.x * duv1.y;
      const float     f = area != 0.0f ? 1.0f / area : 1.0f;  // the old renderer's, for a triangle of no texture area
      const glm::vec3 tangent   = f * (duv2.y * edge1 - duv1.y * edge2);
      const glm::vec3 bitangent = f * (duv2.x * edge1 - duv1.x * edge2);
      const float     hand      = glm::dot(glm::cross(tangent, bitangent), normals[i0]) > 0.0f ? 1.0f : -1.0f;
      for(const uint32_t i : {i0, i1, i2})
        tangents[i] = glm::vec4(glm::vec3(tangents[i]) + tangent, hand);
    }

  // each across its normal, made unit; a vertex no triangle reached has handedness 1, never a 0 that
  // would scale its bitangent away
  for(size_t v = 0; v < count; ++v) {
    const glm::vec3 n       = normals[v];
    const glm::vec3 sum     = glm::vec3(tangents[v]);
    const glm::vec3 across  = sum - n * glm::dot(n, sum);
    const float     length2 = glm::dot(across, across);
    const float     hand    = tangents[v].w < 0.0f ? -1.0f : 1.0f;
    tangents[v] = length2 >= kMinTangentLength2 && std::isfinite(length2) ? glm::vec4(across / std::sqrt(length2), hand) :
                                                                            glm::vec4(glm::vec3(anyTangent(n)), hand);
  }
  return tangents;
}

}  // namespace fv::scene
