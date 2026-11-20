#include "engine/scene/scene.hpp"

#include <format>

namespace fv::scene {

void Bounds::add(const glm::vec3& point)
{
  min = glm::min(min, point);
  max = glm::max(max, point);
}

Bounds Scene::bounds() const
{
  Bounds bounds;
  for(const Placement& placement : placements)
  {
    if(placement.part >= parts.size())
      continue;
    for(const glm::vec3& p : parts[placement.part].positions)
      bounds.add(glm::vec3(placement.toWorld * glm::vec4(p, 1.0f)));
  }
  return bounds;
}

uint64_t Scene::placedTriangleCount() const
{
  uint64_t count = 0;
  for(const Placement& placement : placements)
    if(placement.part < parts.size())
      count += parts[placement.part].triangleCount();
  return count;
}

std::string Scene::firstProblem() const
{
  for(size_t i = 0; i < parts.size(); ++i)
  {
    const Part& part = parts[i];
    if(part.positions.empty() || part.indices.empty())
      return std::format("part {} has no triangles", i);
    if(part.normals.size() != part.positions.size())
      return std::format("part {} has {} normals for {} positions", i, part.normals.size(), part.positions.size());
    if(part.indices.size() % 3 != 0)
      return std::format("part {} has {} indices, not whole triangles", i, part.indices.size());
    if(part.material >= materials.size())
      return std::format("part {} uses material {}, of {}", i, part.material, materials.size());
    for(const uint32_t index : part.indices)
      if(index >= part.positions.size())
        return std::format("part {} has an index {} past its {} vertices", i, index, part.positions.size());
  }
  for(size_t i = 0; i < placements.size(); ++i)
    if(placements[i].part >= parts.size())
      return std::format("placement {} names part {}, of {}", i, placements[i].part, parts.size());
  return {};
}

}  // namespace fv::scene
