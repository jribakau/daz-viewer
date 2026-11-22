#include "engine/render/blas_layout.hpp"

#include <cstring>
#include <limits>
#include <map>
#include <utility>

namespace fv::render {

namespace {
// What parts placed once share a BLAS by: their prop, their transform's bits, the settling set they draw
// (-1 for none) and the posed vertex set they draw (-1 for none), so equal ones meet in a std::map
struct SharedKey {
  uint32_t  prop = 0;
  glm::mat4 toWorld{1.0f};
  int64_t   settling   = -1;
  int64_t   posed      = -1;
  bool      shadowless = false;
};
struct SharedLess {
  bool operator()(const SharedKey& a, const SharedKey& b) const {
    if(a.prop != b.prop)
      return a.prop < b.prop;
    const int order = std::memcmp(&a.toWorld, &b.toWorld, sizeof(glm::mat4));
    if(order != 0)
      return order < 0;
    if(a.settling != b.settling)
      return a.settling < b.settling;
    return a.posed != b.posed ? a.posed < b.posed : a.shadowless < b.shadowless;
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
    const bool     settles = settlingOf[placement.part] >= 0;
    const uint32_t set     = scene.parts[placement.part].vertices;
    const bool     posed   = set < scene.vertices.size() && scene.vertices[set].posed;
    if(placedCount[placement.part] == 1) {
      const SharedKey key{.prop       = placement.prop,
                          .toWorld    = placement.toWorld,
                          .settling   = settlingOf[placement.part],
                          .posed      = posed ? int64_t(set) : -1,
                          .shadowless = placement.shadowless};
      auto [it, added] = sharedByTransform.try_emplace(key, uint32_t(layout.blases.size()));
      if(added) {
        layout.blases.push_back({.settles = settles});
        layout.instances.push_back(
            {.blas = it->second, .toWorld = placement.toWorld, .placement = p, .shadowless = placement.shadowless});
      }
      layout.blases[it->second].parts.push_back(placement.part);
      layout.blases[it->second].placements.push_back(p);
    } else {
      if(ownBlas[placement.part] < 0) {
        ownBlas[placement.part] = int64_t(layout.blases.size());
        layout.blases.push_back({.parts = {placement.part}, .settles = settles});
      }
      layout.instances.push_back({.blas       = uint32_t(ownBlas[placement.part]),
                                  .toWorld    = placement.toWorld,
                                  .placement  = p,
                                  .shadowless = placement.shadowless});
    }
  }

  for(BlasLayout::Blas& blas : layout.blases) {
    blas.firstEntry = uint32_t(layout.entries.size());
    layout.entries.insert(layout.entries.end(), blas.parts.begin(), blas.parts.end());
  }
  return layout;
}

bool movedFar(const std::vector<glm::vec3>& built, const std::vector<glm::vec3>& now) {
  if(built.empty() || built.size() != now.size())
    return false;
  glm::vec3 lo = built[0], hi = built[0], together(0.0f);
  for(size_t v = 0; v < built.size(); ++v) {
    lo = glm::min(lo, built[v]);
    hi = glm::max(hi, built[v]);
    together += now[v] - built[v];
  }
  together /= float(built.size());
  float apart = 0.0f;
  for(size_t v = 0; v < built.size(); ++v)
    apart += glm::length(now[v] - built[v] - together);
  return apart / float(built.size()) > glm::length(hi - lo) * kRefitFarShare;
}

BlasMake blasMakeOf(bool polish, std::optional<BlasBefore> before) {
  if(polish)
    return BlasMake::Polished;
  if(!before)
    return BlasMake::Compacted;
  return before->refittable && !before->movedFar ? BlasMake::Refit : BlasMake::Refittable;
}

HitOwners hitOwners(const BlasLayout& layout, const scene::RenderScene& scene) {
  HitOwners owners;
  owners.first.reserve(layout.instances.size());
  for(uint32_t i = 0; i < layout.instances.size(); ++i) {
    owners.first.push_back(uint32_t(owners.owners.size()));
    const auto geometries = uint32_t(layout.blases[layout.instances[i].blas].parts.size());
    for(uint32_t g = 0; g < geometries; ++g) {
      const scene::Placement& placement = scene.placements[layout.placementOf(i, g)];
      owners.owners.push_back({.prop = placement.prop, .node = placement.node, .part = placement.modelPart});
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

std::vector<uint32_t> entryNodes(const BlasLayout& layout, const scene::RenderScene& scene) {
  constexpr uint32_t    kUnplaced = std::numeric_limits<uint32_t>::max();
  std::vector<uint32_t> nodeOfPart(scene.parts.size(), kUnplaced);
  for(const scene::Placement& placement : scene.placements)
    if(placement.part < nodeOfPart.size() && nodeOfPart[placement.part] == kUnplaced)
      nodeOfPart[placement.part] = placement.node;
  std::vector<uint32_t> nodes;
  nodes.reserve(layout.entries.size());
  for(const uint32_t part : layout.entries)
    nodes.push_back(nodeOfPart[part] == kUnplaced ? 0 : nodeOfPart[part]);
  return nodes;
}

}  // namespace fv::render
