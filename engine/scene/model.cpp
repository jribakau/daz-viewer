#include "engine/scene/model.hpp"

#include "engine/core/parallel.hpp"

#include <algorithm>
#include <format>

namespace fv::scene {

namespace {

// A vertex whose weights add up to less than this isn't moved by its skin: it stays where it is
constexpr float kMinWeightSum = 1e-6f;
// A joint matrix whose 3 x 3 part has a determinant smaller than this flattens what it moves: it has
// no inverse transpose, so its normals count for nothing
constexpr float kMinJointDeterminant = 1e-12f;

// A skin as its joints stand: each joint's matrix takes a vertex from the bind space into the world
struct JointMatrices {
  std::vector<glm::mat4> positions;
  std::vector<glm::mat3> normals;  // each one's inverse transpose, which keeps normals perpendicular
};

JointMatrices jointsOf(const Skin& skin, const std::vector<glm::mat4>& world) {
  JointMatrices joints;
  for(size_t j = 0; j < skin.joints.size(); ++j) {
    const glm::mat4 joint = world[skin.joints[j]] * skin.inverseBinds[j];
    const glm::mat3 turn(joint);
    joints.positions.push_back(joint);
    joints.normals.push_back(std::abs(glm::determinant(turn)) > kMinJointDeterminant ? glm::transpose(glm::inverse(turn)) :
                                                                                       glm::mat3(0.0f));
  }
  return joints;
}

// Poses a skinned vertex set's positions, and its normals if it has them, in place
void poseVertices(const ModelVertices& set, const JointMatrices& joints, Vertices& out) {
  const size_t count = out.positions.size();
  for(size_t v = 0; v < count; ++v) {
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
    out.positions[v] = glm::vec3(position * glm::vec4(out.positions[v], 1.0f)) / sum;
    if(!out.normals.empty()) {
      const glm::vec3 turned = normal * out.normals[v];
      const float     length = glm::length(turned);
      if(length > 0.0f)
        out.normals[v] = turned / length;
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

std::string Model::firstProblem() const {
  for(size_t i = 0; i < nodes.size(); ++i)
    if(nodes[i].parent && *nodes[i].parent >= i)
      return std::format("node {} comes before its parent {}", i, *nodes[i].parent);
  for(size_t s = 0; s < skins.size(); ++s) {
    if(skins[s].inverseBinds.size() != skins[s].joints.size())
      return std::format("skin {} has {} joints but {} inverse bind matrices", s, skins[s].joints.size(),
                         skins[s].inverseBinds.size());
    for(const uint32_t joint : skins[s].joints)
      if(joint >= nodes.size())
        return std::format("skin {} has a joint {} that isn't one of the {} nodes", s, joint, nodes.size());
  }
  for(size_t i = 0; i < vertices.size(); ++i) {
    const ModelVertices& set   = vertices[i];
    const size_t         count = set.vertices.positions.size();
    if(!set.vertices.normals.empty() && set.vertices.normals.size() != count)
      return std::format("vertex set {} has {} normals for {} positions", i, set.vertices.normals.size(), count);
    if(!set.vertices.texCoords.empty() && set.vertices.texCoords.size() != count)
      return std::format("vertex set {} has {} texture coordinates for {} positions", i, set.vertices.texCoords.size(), count);
    if(!set.vertices.tangents.empty() && set.vertices.tangents.size() != count)
      return std::format("vertex set {} has {} tangents for {} positions", i, set.vertices.tangents.size(), count);
    if(set.skin && *set.skin >= skins.size())
      return std::format("vertex set {} is posed by skin {}, which doesn't exist", i, *set.skin);
    for(const Influences& influences : set.influences) {
      if(!set.skin || influences.joints.size() != count || influences.weights.size() != count)
        return std::format("vertex set {} has influences that aren't one a vertex of a skin", i);
      const size_t jointCount = skins[*set.skin].joints.size();
      for(size_t v = 0; v < count; ++v)
        for(glm::length_t k = 0; k < glm::vec4::length(); ++k)
          if(influences.weights[v][k] > 0.0f && influences.joints[v][k] >= jointCount)
            return std::format("vertex set {}: vertex {} is weighted to joint {} of a skin of {}", i, v,
                               influences.joints[v][k], jointCount);
    }
  }
  for(size_t m = 0; m < materials.size(); ++m)
    for(const TextureRef* texture : materials[m].textures())
      if(texture->image && *texture->image >= images.size())
        return std::format("material {} reads image {}, which doesn't exist", m, *texture->image);
  for(size_t p = 0; p < parts.size(); ++p) {
    const Part& part = parts[p];
    if(part.vertices >= vertices.size())
      return std::format("part {} indexes vertex set {}, which doesn't exist", p, part.vertices);
    if(part.material >= materials.size())
      return std::format("part {} has material {}, which doesn't exist", p, part.material);
    const size_t count = vertices[part.vertices].vertices.positions.size();
    for(const uint32_t index : part.indices)
      if(index >= count)
        return std::format("part {} has an index {} past its {} vertices", p, index, count);
  }
  for(const NodePlacement& placement : placements)
    if(placement.part >= parts.size() || placement.node >= nodes.size())
      return std::format("a placement of part {} at node {} names one that doesn't exist", placement.part, placement.node);
  return {};
}

void flatten(const Model& model, const NodePose& pose, const glm::mat4& toWorld, RenderScene& into) {
  const auto materialBase = uint32_t(into.materials.size());
  const auto vertexBase   = uint32_t(into.vertices.size());
  const auto partBase     = uint32_t(into.parts.size());

  // every node in the world, the model's roots placed by toWorld: a parent comes before its children
  const bool             posed = pose.size() == model.nodes.size();
  std::vector<glm::mat4> world(model.nodes.size());
  for(size_t i = 0; i < model.nodes.size(); ++i) {
    const glm::mat4& local = posed ? pose[i] : model.nodes[i].local;
    world[i]               = (model.nodes[i].parent ? world[*model.nodes[i].parent] : toWorld) * local;
  }
  std::vector<JointMatrices> skins;
  for(const Skin& skin : model.skins)
    skins.push_back(jointsOf(skin, world));

  // the vertex sets: a skinned one posed into the world, the rest as they are (their placements put them)
  into.vertices.resize(vertexBase + model.vertices.size());
  core::parallelFor(model.vertices.size(), core::backgroundThreads(), [&](size_t i) {
    const ModelVertices& set = model.vertices[i];
    Vertices&            out = into.vertices[vertexBase + i];
    out                      = set.vertices;
    if(set.skin)
      poseVertices(set, skins[*set.skin], out);
  });

  // the images, each once however many times it is flattened: where each of the model's is in `into`
  std::vector<uint32_t> imageAt(model.images.size());
  for(size_t i = 0; i < model.images.size(); ++i) {
    const auto found = std::ranges::find(into.images, model.images[i]);
    imageAt[i]       = uint32_t(found - into.images.begin());
    if(found == into.images.end())
      into.images.push_back(model.images[i]);
  }
  for(Material material : model.materials) {
    for(TextureRef* texture : material.textures())
      if(texture->image)
        texture->image = imageAt[*texture->image];
    into.materials.push_back(std::move(material));
  }
  for(const Part& part : model.parts)
    into.parts.push_back({.vertices = vertexBase + part.vertices, .indices = part.indices, .material = materialBase + part.material});
  for(const NodePlacement& placement : model.placements) {
    const bool skinned = model.vertices[model.parts[placement.part].vertices].skin.has_value();
    into.placements.push_back({.part = partBase + placement.part, .toWorld = skinned ? glm::mat4(1.0f) : world[placement.node]});
  }
}

}  // namespace fv::scene
