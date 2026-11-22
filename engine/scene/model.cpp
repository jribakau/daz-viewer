#include "engine/scene/model.hpp"

#include "engine/core/parallel.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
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
  // each as a uniform scale times a turn and a move: its dual quaternion (the turn, and half the move
  // times it), and the scale; a scale of 0 for a joint that is no such thing (mirrored, flattened)
  std::vector<glm::quat> real, dual;
  std::vector<float>     scale;
};

JointMatrices jointsOf(const Skin& skin, const std::vector<glm::mat4>& world) {
  JointMatrices joints;
  for(size_t j = 0; j < skin.joints.size(); ++j) {
    const glm::mat4 joint = world[skin.joints[j]] * skin.inverseBinds[j];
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
    if(!set.dualQuaternion.empty() && set.dualQuaternion.size() != count)
      return std::format("vertex set {} has {} dual quaternion shares for {} positions", i, set.dualQuaternion.size(), count);
    if(set.skin && *set.skin >= skins.size())
      return std::format("vertex set {} is posed by skin {}, which doesn't exist", i, *set.skin);
    if(set.subdivision && set.strands)
      return std::format("vertex set {} is both subdivided and strands", i);
    if(set.strands)
      if(std::string problem = set.strands->firstProblem(count); !problem.empty())
        return std::format("vertex set {}'s strands: {}", i, problem);
    if(set.subdivision) {
      if(set.subdivision->cageCount != count)
        return std::format("vertex set {} has {} positions for a subdivision of a cage of {}", i, count, set.subdivision->cageCount);
      if(std::string problem = set.subdivision->firstProblem(); !problem.empty())
        return std::format("vertex set {}'s subdivision: {}", i, problem);
      if(set.detail)
        if(std::string problem = set.detail->firstProblem(*set.subdivision); !problem.empty())
          return std::format("vertex set {}'s detail: {}", i, problem);
    } else if(set.detail)
      return std::format("vertex set {} has detail and no subdivision", i);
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
  if(!surfaces.empty() && surfaces.size() != materials.size())
    return std::format("it says what {} materials are surfaces of, of {}", surfaces.size(), materials.size());
  for(size_t p = 0; p < parts.size(); ++p) {
    const Part& part = parts[p];
    if(part.vertices >= vertices.size())
      return std::format("part {} indexes vertex set {}, which doesn't exist", p, part.vertices);
    if(part.material >= materials.size())
      return std::format("part {} has material {}, which doesn't exist", p, part.material);
    const size_t count = vertices[part.vertices].drawnCount();
    for(const uint32_t index : part.indices)
      if(index >= count)
        return std::format("part {} has an index {} past its {} vertices", p, index, count);
  }
  for(const NodePlacement& placement : placements)
    if(placement.part >= parts.size() || placement.node >= nodes.size())
      return std::format("a placement of part {} at node {} names one that doesn't exist", placement.part, placement.node);
  for(size_t i = 0; i < lights.size(); ++i)
    if(lights[i].node >= nodes.size())
      return std::format("light {} is at node {}, of {}", i, lights[i].node, nodes.size());
  return {};
}

void flatten(const Model& model, const NodePose& pose, const glm::mat4& toWorld, RenderScene& into, const FlattenOptions& options) {
  const auto materialBase = uint32_t(into.materials.size());
  const auto vertexBase   = uint32_t(into.vertices.size());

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

  // the vertex sets: a skinned one posed into the world, the rest as they are (their placements put
  // them); a subdivision surface's cage refined once posed, its detail sized as the world sizes it
  const float worldScale = std::cbrt(std::abs(glm::determinant(glm::mat3(toWorld))));
  // where each vertex set goes in `into`: none for a hidden one, which is left out whole
  std::vector<std::optional<uint32_t>> vertexAt(model.vertices.size());
  auto                                 drawnSets = vertexBase;
  for(size_t i = 0; i < model.vertices.size(); ++i)
    if(!std::ranges::binary_search(options.hidden, uint32_t(i)))
      vertexAt[i] = drawnSets++;
  into.vertices.resize(drawnSets);
  // strand hair that settles, posed into the world by its skin: its cage, posed, kept for the renderer
  const auto settles = [&](const ModelVertices& set) {
    return options.settleStrands && set.strands && set.skin && set.strands->settles();
  };
  std::vector<std::vector<glm::vec3>> cages(model.vertices.size());
  core::parallelFor(model.vertices.size(), core::backgroundThreads(), [&](size_t i) {
    if(!vertexAt[i])
      return;
    const ModelVertices& set = model.vertices[i];
    Vertices&            out = into.vertices[*vertexAt[i]];
    out                      = set.vertices;
    if(set.skin)
      poseVertices(set, skins[*set.skin], out);
    if(set.subdivision)
      out = refine(*set.subdivision, out.positions, set.detail.get(), set.skin ? worldScale : 1.0f);
    if(set.strands) {
      if(settles(set))
        cages[i] = out.positions;
      out = expandStrands(*set.strands, out.positions);
    }
  });
  for(size_t i = 0; i < model.vertices.size(); ++i)
    if(vertexAt[i] && settles(model.vertices[i]))
      into.settling.push_back({.vertices = *vertexAt[i], .strands = model.vertices[i].strands, .cage = std::move(cages[i])});

  // the images, each once however many times it is flattened: where each of the model's is in `into`;
  // its materials as the document has them, in place of its own
  const std::vector<Material>& materials = options.materials ? options.materials->materials : model.materials;
  const std::vector<std::shared_ptr<const Image>>& images = options.materials ? options.materials->images : model.images;
  std::vector<uint32_t> imageAt(images.size());
  for(size_t i = 0; i < images.size(); ++i) {
    const auto found = std::ranges::find(into.images, images[i]);
    imageAt[i]       = uint32_t(found - into.images.begin());
    if(found == into.images.end())
      into.images.push_back(images[i]);
  }
  for(Material material : materials) {
    for(TextureRef* texture : material.textures())
      if(texture->image)
        texture->image = imageAt[*texture->image];
    into.materials.push_back(std::move(material));
  }
  // the parts of the vertex sets drawn, each where it goes in `into`
  std::vector<std::optional<uint32_t>> partAt(model.parts.size());
  for(size_t p = 0; p < model.parts.size(); ++p) {
    const Part& part = model.parts[p];
    if(!vertexAt[part.vertices])
      continue;
    partAt[p] = uint32_t(into.parts.size());
    into.parts.push_back({.vertices = *vertexAt[part.vertices], .indices = part.indices, .material = materialBase + part.material});
  }
  for(const NodePlacement& placement : model.placements) {
    if(!partAt[placement.part])
      continue;
    const bool skinned = model.vertices[model.parts[placement.part].vertices].skin.has_value();
    into.placements.push_back({.part      = *partAt[placement.part],
                               .toWorld   = skinned ? glm::mat4(1.0f) : world[placement.node],
                               .prop      = options.prop,
                               .node      = placement.node,
                               .modelPart = placement.part});
  }
  // a light where its node stands, shining down its -Z; one whose node is scaled to nothing points
  // nowhere, and is left out, as is one of a worn item hidden
  for(size_t l = 0; l < model.lights.size(); ++l) {
    if(std::ranges::binary_search(options.hiddenLights, uint32_t(l)))
      continue;
    const NodeLight& light = model.lights[l];
    const glm::mat4& at    = world[light.node];
    const glm::vec3  down  = -glm::vec3(at[2]);
    if(!(glm::length(down) > 0.0f))
      continue;
    into.lights.push_back({.light = light.light, .position = glm::vec3(at[3]), .direction = glm::normalize(down)});
  }
}

}  // namespace fv::scene
