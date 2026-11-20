#include "engine/render/blas_layout.hpp"

#include <cstring>
#include <map>

namespace fv::render {

namespace {
// Orders transforms by their bits, so equal matrices meet in a std::map
struct MatrixLess
{
  bool operator()(const glm::mat4& a, const glm::mat4& b) const { return std::memcmp(&a, &b, sizeof(glm::mat4)) < 0; }
};
}  // namespace

BlasLayout layOutBlases(const scene::Scene& scene)
{
  BlasLayout layout;
  std::vector<uint32_t> placedCount(scene.parts.size(), 0);
  for(const scene::Placement& placement : scene.placements)
    if(placement.part < scene.parts.size())
      ++placedCount[placement.part];

  std::map<glm::mat4, uint32_t, MatrixLess> sharedByTransform;  // the BLAS of the parts placed once there
  std::vector<int64_t>                      ownBlas(scene.parts.size(), -1);
  for(const scene::Placement& placement : scene.placements)
  {
    if(placement.part >= scene.parts.size())
      continue;
    if(placedCount[placement.part] == 1)
    {
      auto [it, added] = sharedByTransform.try_emplace(placement.toWorld, uint32_t(layout.blases.size()));
      if(added)
      {
        layout.blases.emplace_back();
        layout.instances.push_back({.blas = it->second, .toWorld = placement.toWorld});
      }
      layout.blases[it->second].parts.push_back(placement.part);
    }
    else
    {
      if(ownBlas[placement.part] < 0)
      {
        ownBlas[placement.part] = int64_t(layout.blases.size());
        layout.blases.push_back({.parts = {placement.part}});
      }
      layout.instances.push_back({.blas = uint32_t(ownBlas[placement.part]), .toWorld = placement.toWorld});
    }
  }

  for(BlasLayout::Blas& blas : layout.blases)
  {
    blas.firstEntry = uint32_t(layout.entries.size());
    layout.entries.insert(layout.entries.end(), blas.parts.begin(), blas.parts.end());
  }
  return layout;
}

}  // namespace fv::render
