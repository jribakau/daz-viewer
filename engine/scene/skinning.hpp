#pragma once

#include "engine/scene/model.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <vector>

namespace fv::scene::detail {

/// A skin as its joints stand: each joint's matrix takes a vertex from the bind space into the space its
/// nodes were posed in (the world's, or the model's own)
struct JointMatrices {
  std::vector<glm::mat4> positions;
  std::vector<glm::mat3> normals;  ///< each one's inverse transpose, which keeps normals perpendicular
  /// Each as a uniform scale times a turn and a move: its dual quaternion (the turn, and half the move
  /// times it), and the scale; a scale of 0 for a joint that is no such thing (mirrored, flattened)
  std::vector<glm::quat> real, dual;
  std::vector<float>     scale;
};

/// `skin`'s joints where `nodes` (each node's matrix, as posed) stand them
JointMatrices jointsOf(const Skin& skin, const std::vector<glm::mat4>& nodes);

/// Poses a skinned vertex set's positions, and its normals and tangents if it has them, in place: each
/// vertex by its joints, blended by its weights (and by its share of their dual quaternions' blend), a
/// large set's on the pool's threads (core::parallelFor)
void poseVertices(const ModelVertices& set, const JointMatrices& joints, Vertices& out);

/// The joints of its skin that move any of `set`'s vertices (a weight above 0), each once, in order
std::vector<uint16_t> jointsUsed(const ModelVertices& set);

}  // namespace fv::scene::detail
