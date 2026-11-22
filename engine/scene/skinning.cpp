#include "engine/scene/skinning.hpp"

#include "engine/core/parallel.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace fv::scene::detail {

namespace {

// A vertex whose weights add up to less than this isn't moved by its skin: it stays where it is
constexpr float kMinWeightSum = 1e-6f;
// The vertices a thread poses at a time: enough that handing them out costs nothing beside them (a few
// tens of microseconds' work), few enough that a figure's body is shared between the threads
constexpr size_t kPoseRun = 16384;
// A joint matrix whose 3 x 3 part has a determinant smaller than this flattens what it moves: it has
// no inverse transpose, so its normals count for nothing
constexpr float kMinJointDeterminant = 1e-12f;

// A vertex's dual quaternion blend: the weighted sum of its joints' (each turned to the first's side,
// so a joint's two quaternions don't cancel), normalized; and their scales' weighted mean. None when
// a joint isn't a uniform scale times a turn and a move.
struct DualBlend {
  glm::quat real  = glm::quat(0.0f, 0.0f, 0.0f, 0.0f);
  glm::quat dual  = glm::quat(0.0f, 0.0f, 0.0f, 0.0f);
  float     scale = 0.0f;
};
std::optional<DualBlend> dualBlend(const ModelVertices& set, const JointMatrices& joints, size_t v) {
  DualBlend        out;
  float            sum   = 0.0f;
  const glm::quat* first = nullptr;
  for(const Influences& influences : set.influences)
    for(glm::length_t k = 0; k < glm::vec4::length(); ++k) {
      const float weight = influences.weights[v][k];
      if(!(weight > 0.0f))
        continue;
      const uint16_t joint = influences.joints[v][k];
      if(joints.scale[joint] <= 0.0f)
        return std::nullopt;
      if(!first)
        first = &joints.real[joint];
      const float side = glm::dot(*first, joints.real[joint]) < 0.0f ? -weight : weight;
      out.real += side * joints.real[joint];
      out.dual += side * joints.dual[joint];
      out.scale += weight * joints.scale[joint];
      sum += weight;
    }
  const float length = glm::length(out.real);
  if(sum < kMinWeightSum || length <= 0.0f)
    return std::nullopt;
  out.real /= length;
  out.dual /= length;
  out.scale /= sum;
  return out;
}

// Poses vertices `first` to `last` of a skinned set in place (poseVertices')
void poseRun(const ModelVertices& set, const JointMatrices& joints, Vertices& out, size_t first, size_t last);

}  // namespace

JointMatrices jointsOf(const Skin& skin, const std::vector<glm::mat4>& nodes) {
  JointMatrices joints;
  for(size_t j = 0; j < skin.joints.size(); ++j) {
    const glm::mat4 joint = nodes[skin.joints[j]] * skin.inverseBinds[j];
    const glm::mat3 turn(joint);
    const float     determinant = glm::determinant(turn);
    joints.positions.push_back(joint);
    joints.normals.push_back(std::abs(determinant) > kMinJointDeterminant ? glm::transpose(glm::inverse(turn)) : glm::mat3(0.0f));
    const float scale = determinant > kMinJointDeterminant ? std::cbrt(determinant) : 0.0f;
    const glm::quat real = scale > 0.0f ? glm::normalize(glm::quat_cast(turn / scale)) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    const glm::vec3 move = scale > 0.0f ? glm::vec3(joint[3]) / scale : glm::vec3(0.0f);
    joints.real.push_back(real);
    joints.dual.push_back(0.5f * glm::quat(0.0f, move.x, move.y, move.z) * real);
    joints.scale.push_back(scale);
  }
  return joints;
}

void poseVertices(const ModelVertices& set, const JointMatrices& joints, Vertices& out) {
  // in runs of vertices, each its own: a hair's million points are posed on every thread
  const size_t count = out.positions.size();
  const size_t runs  = (count + kPoseRun - 1) / kPoseRun;
  core::parallelFor(runs, core::backgroundThreads(),
                    [&](size_t run) { poseRun(set, joints, out, run * kPoseRun, std::min(count, (run + 1) * kPoseRun)); });
}

namespace {
void poseRun(const ModelVertices& set, const JointMatrices& joints, Vertices& out, size_t first, size_t last) {
  for(size_t v = first; v < last; ++v) {
    glm::mat4 position(0.0f);
    glm::mat3 normal(0.0f);
    float     sum = 0.0f;
    for(const Influences& influences : set.influences)
      for(glm::length_t k = 0; k < glm::vec4::length(); ++k) {
        const float weight = influences.weights[v][k];
        if(!(weight > 0.0f))  // a NaN weight counts for nothing too
          continue;
        const uint16_t joint = influences.joints[v][k];
        position += weight * joints.positions[joint];
        normal += weight * joints.normals[joint];
        sum += weight;
      }
    if(sum < kMinWeightSum)
      continue;
    // the blend of affine matrices has `sum` where a matrix has its 1
    const glm::vec3 at = out.positions[v];
    out.positions[v]   = glm::vec3(position * glm::vec4(at, 1.0f)) / sum;
    glm::vec3 facing   = out.normals.empty() ? glm::vec3(0.0f) : normal * out.normals[v];
    // its share of the dual quaternions' blend: turned, moved, then scaled
    const float share = set.dualQuaternion.empty() ? 0.0f : std::clamp(set.dualQuaternion[v], 0.0f, 1.0f);
    if(share > 0.0f)
      if(const auto blend = dualBlend(set, joints, v)) {
        const glm::quat move = 2.0f * blend->dual * glm::conjugate(blend->real);
        out.positions[v] =
            glm::mix(out.positions[v], blend->scale * (blend->real * at + glm::vec3(move.x, move.y, move.z)), share);
        if(!out.normals.empty())
          facing = glm::mix(glm::normalize(facing), blend->real * out.normals[v], share);
      }
    if(!out.normals.empty()) {
      const float length = glm::length(facing);
      if(length > 0.0f)
        out.normals[v] = facing / length;
    }
    // a tangent runs along the surface: it turns as the positions do (the shader makes it
    // perpendicular to the normal again)
    if(!out.tangents.empty()) {
      const glm::vec3 turned = glm::mat3(position) * glm::vec3(out.tangents[v]);
      const float     length = glm::length(turned);
      if(length > 0.0f)
        out.tangents[v] = glm::vec4(turned / length, out.tangents[v].w);
    }
  }
}

}  // namespace

std::vector<uint16_t> jointsUsed(const ModelVertices& set) {
  std::vector<bool> used;
  for(const Influences& influences : set.influences)
    for(size_t v = 0; v < influences.joints.size() && v < influences.weights.size(); ++v)
      for(glm::length_t k = 0; k < glm::vec4::length(); ++k)
        if(influences.weights[v][k] > 0.0f) {
          const uint16_t joint = influences.joints[v][k];
          if(joint >= used.size())
            used.resize(size_t(joint) + 1, false);
          used[joint] = true;
        }
  std::vector<uint16_t> out;
  for(size_t j = 0; j < used.size(); ++j)
    if(used[j])
      out.push_back(uint16_t(j));
  return out;
}

}  // namespace fv::scene::detail
