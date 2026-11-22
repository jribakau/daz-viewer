#include "engine/session/session_draw.hpp"

namespace fv::session::detail {

std::shared_ptr<scene::RenderScene> DrawCache::flatten(const doc::Scene& version, DrawStats& stats) {
  auto                      scene = std::make_shared<scene::RenderScene>();
  std::map<uint32_t, Entry> next;
  for(const doc::Prop& prop : version.props) {
    if(!prop.model)
      continue;
    const auto found = m_props.find(prop.id);
    Entry*     last  = found != m_props.end() ? &found->second : nullptr;
    if(!doc::drawn(version, prop)) {
      if(last && last->model == prop.model) {
        // hidden: kept as it was, to be shown again, and what it drew said, for the GPU to keep too
        const scene::RenderScene& flat = last->flat->scene;
        for(size_t set = 0; set < flat.vertices.size(); ++set)
          scene->hidden.vertices.push_back(flat.vertices.item(set));
        scene->hidden.images.insert(scene->hidden.images.end(), flat.images.begin(), flat.images.end());
        next.emplace(prop.id, std::move(*last));
      }
      continue;
    }
    const glm::mat4 toWorld = doc::toWorld(version, prop);
    Entry entry{.model = prop.model, .pose = prop.pose, .materials = prop.materials, .settle = prop.settleHair};
    if(last && last->model == prop.model && last->pose == prop.pose && last->materials == prop.materials
       && last->settle == prop.settleHair && (last->flat->scene.settling.empty() || last->flat->toWorld == toWorld))
      entry.flat = last->flat;  // as it was: placed anew
    else {
      entry.flat = scene::flattenProp(
          *prop.model, prop.pose, toWorld,
          {.settleStrands = prop.settleHair, .prop = prop.id, .materials = doc::drawnMaterials(prop), .skinInPlace = true},
          last ? last->flat.get() : nullptr);
      stats.setsMade += entry.flat->made;
    }
    stats.sets += uint32_t(entry.flat->scene.vertices.size());
    scene::placeProp(*entry.flat, toWorld, *scene);
    next.insert_or_assign(prop.id, std::move(entry));
  }
  m_props = std::move(next);
  return scene;
}

}  // namespace fv::session::detail
