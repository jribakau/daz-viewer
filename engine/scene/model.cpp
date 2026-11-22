#include "engine/scene/model.hpp"

#include "engine/scene/flat_prop.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace fv::scene {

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
  placeProp(*flattenProp(model, pose, toWorld, options), toWorld, into);
}

}  // namespace fv::scene
