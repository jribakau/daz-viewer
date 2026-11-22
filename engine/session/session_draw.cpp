#include "engine/session/session_draw.hpp"

#include "engine/session/session_props.hpp"
#include "engine/session/session_wardrobe.hpp"

namespace fv::session::detail {

std::shared_ptr<scene::RenderScene> DrawCache::flatten(const doc::Scene& version, DrawStats& stats, const DrawOptions& options) {
  auto                         scene = std::make_shared<scene::RenderScene>();
  std::map<uint32_t, Entry>    next;
  std::map<uint32_t, uint32_t> bases;
  for(const doc::Prop& prop : version.props) {
    if(!prop.model)
      continue;
    const auto found = m_props.find(prop.id);
    Entry*     last  = found != m_props.end() ? &found->second : nullptr;
    if(!doc::drawn(version, prop) || !isolatedIn(version, prop, options.isolated)) {
      if(last && last->model == prop.model) {
        // hidden: kept as it was, to be shown again, and what it drew said, for the GPU to keep too
        const scene::RenderScene& flat = last->flat->scene;
        for(size_t set = 0; set < flat.vertices.size(); ++set)
          if(set >= last->flat->sets.size() || !last->flat->sets[set].unmade)
            scene->hidden.vertices.push_back(flat.vertices.item(set));
        scene->hidden.images.insert(scene->hidden.images.end(), flat.images.begin(), flat.images.end());
        next.emplace(prop.id, std::move(*last));
      }
      continue;
    }
    const glm::mat4 toWorld = doc::toWorld(version, prop);
    Entry           entry{.model        = prop.model,
                          .pose         = prop.pose,
                          .materials    = prop.materials,
                          .settle       = prop.settleHair,
                          .hiddenSets   = hiddenSets(prop),
                          .hiddenLights = hiddenLights(prop)};
    if(last && last->model == prop.model && last->pose == prop.pose && last->materials == prop.materials
       && last->settle == prop.settleHair && last->hiddenSets == entry.hiddenSets && last->hiddenLights == entry.hiddenLights
       && (last->flat->scene.settling.empty() || last->flat->toWorld == toWorld))
      entry.flat = last->flat;  // as it was: placed anew
    else {
      entry.flat = scene::flattenProp(*prop.model, prop.pose, toWorld,
                                      {.settleStrands = prop.settleHair,
                                       .prop          = prop.id,
                                       .materials     = doc::drawnMaterials(prop),
                                       .hidden        = entry.hiddenSets,
                                       .hiddenLights  = entry.hiddenLights,
                                       .skinInPlace   = true},
                                      last ? last->flat.get() : nullptr);
      stats.setsMade += entry.flat->made;
    }
    stats.sets += uint32_t(entry.flat->scene.vertices.size());
    const size_t lit = scene->lights.size();
    bases[prop.id]   = uint32_t(scene->materials.size());
    scene::placeProp(*entry.flat, toWorld, *scene);
    mixLights(*scene, lit, options.mix.lamp(lampGroup(prop)));  // its lights at their lamp group's level
    next.insert_or_assign(prop.id, std::move(entry));
  }
  mixGlow(*scene, options.mix[scene::LightMix::Group::Glow]);
  m_props         = std::move(next);
  m_materialBases = std::move(bases);
  return scene;
}

}  // namespace fv::session::detail
