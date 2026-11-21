#pragma once

#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace fv::scene {

/// Tangents for a vertex set's normal maps and weaves (Vertices::tangents), made as the old renderer
/// made them (tinygltf::utils::computeTangents, after Lengyel's Foundations of Game Engine
/// Development 2): each triangle's texture-space tangent added to its corners' and its handedness
/// left to them, then each vertex's made perpendicular to its normal. Only the triangles `lists`
/// hold count, so the set's parts that read none don't bend the others'; an index past the set is
/// skipped.
/// @return one a position; empty when the set has no normals or no texture coordinates
[[nodiscard]] std::vector<glm::vec4> tangentsOf(const Vertices& vertices, std::span<const std::span<const uint32_t>> lists);

/// A unit tangent perpendicular to unit `normal`, of handedness 1, where the texture gives none
/// (nvshaders' makeFastTangent, Max's orthonormal basis, so the shader's fallback matches)
[[nodiscard]] glm::vec4 anyTangent(const glm::vec3& normal);

}  // namespace fv::scene
