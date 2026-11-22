#include "engine/render/blas_layout.hpp"

#include <cstring>
#include <map>
#include <utility>

namespace fv::render {

namespace {
// Orders transforms by their bits, then by the settling set they draw, so equal ones meet in a std::map
using SharedKey = std::pair<glm::mat4, int64_t>;
struct SharedLess {
  bool operator()(const SharedKey& a, const SharedKey& b) const {
    const int order = std::memcmp(&a.first, &b.first, sizeof(glm::mat4));
    return order != 0 ? order < 0 : a.second < b.second;
  }
};
}  // namespace

BlasLayout layOutBlases(const scene::RenderScene& scene) {
  BlasLayout            layout;
  std::vector<uint32_t> placedCount(scene.parts.size(), 0);
  for(const scene::Placement& placement : scene.placements)
    if(placement.part < scene.parts.size())
      ++placedCount[placement.part];

  // each part's settling set, -1 for none
  std::vector<int64_t> settlingOf(scene.parts.size(), -1);
  for(size_t s = 0; s < scene.settling.size(); ++s)
    for(size_t p = 0; p < scene.parts.size(); ++p)
      if(scene.parts[p].vertices == scene.settling[s].vertices)
        settlingOf[p] = int64_t(s);

  std::map<SharedKey, uint32_t, SharedLess> sharedByTransform;  // the BLAS of the parts placed once there
  std::vector<int64_t>                      ownBlas(scene.parts.size(), -1);
  for(uint32_t p = 0; p < scene.placements.size(); ++p) {
    const scene::Placement& placement = scene.placements[p];
    if(placement.part >= scene.parts.size())
      continue;
    const bool settles = settlingOf[placement.part] >= 0;
    if(placedCount[placement.part] == 1) {
      auto [it, added] =
          sharedByTransform.try_emplace({placement.toWorld, settlingOf[placement.part]}, uint32_t(layout.blases.size()));
      if(added) {
        layout.blases.push_back({.settles = settles});
        layout.instances.push_back({.blas = it->second, .toWorld = placement.toWorld, .placement = p});
      }
      layout.blases[it->second].parts.push_back(placement.part);
      layout.blases[it->second].placements.push_back(p);
    } else {
      if(ownBlas[placement.part] < 0) {
        ownBlas[placement.part] = int64_t(layout.blases.size());
        layout.blases.push_back({.parts = {placement.part}, .settles = settles});
      }
      layout.instances.push_back({.blas = uint32_t(ownBlas[placement.part]), .toWorld = placement.toWorld, .placement = p});
    }
  }

  for(BlasLayout::Blas& blas : layout.blases) {
    blas.firstEntry = uint32_t(layout.entries.size());
    layout.entries.insert(layout.entries.end(), blas.parts.begin(), blas.parts.end());
  }
  return layout;
}

HitOwners hitOwners(const BlasLayout& layout, const scene::RenderScene& scene) {
  HitOwners owners;
  owners.first.reserve(layout.instances.size());
  for(uint32_t i = 0; i < layout.instances.size(); ++i) {
    owners.first.push_back(uint32_t(owners.owners.size()));
    const auto geometries = uint32_t(layout.blases[layout.instances[i].blas].parts.size());
    for(uint32_t g = 0; g < geometries; ++g) {
      const uint32_t          at        = layout.placementOf(i, g);
      const scene::Placement& placement = scene.placements[at];
      owners.owners.push_back({.prop = placement.prop, .node = placement.node, .part = placement.modelPart, .placement = at});
    }
  }
  return owners;
}

std::vector<uint32_t> entryProps(const BlasLayout& layout, const scene::RenderScene& scene) {
  std::vector<uint32_t> propOfPart(scene.parts.size(), 0);
  for(const scene::Placement& placement : scene.placements)
    if(placement.part < propOfPart.size())
      propOfPart[placement.part] = placement.prop;
  std::vector<uint32_t> props;
  props.reserve(layout.entries.size());
  for(const uint32_t part : layout.entries)
    props.push_back(propOfPart[part]);
  return props;
}

}  // namespace fv::render
