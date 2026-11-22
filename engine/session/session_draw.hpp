#pragma once

#include "engine/doc/document.hpp"
#include "engine/scene/flat_prop.hpp"
#include "engine/scene/light_mix.hpp"
#include "engine/scene/scene.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <vector>

/// What the session's draws make of a version of the document on its draw worker (session_draw.cpp)
namespace fv::session::detail {

/// What a draw's flatten did, for the log
struct DrawStats {
  double   flattenMs = 0;  ///< flattening and placing the version's props, and their bounds
  uint32_t sets      = 0;  ///< the vertex sets drawn
  uint32_t setsMade  = 0;  ///< of those, made (posed, refined) rather than shared with a flatten before
};

/// What a draw is flattened with beyond the version: what isn't an edit of it
struct DrawOptions {
  /// The props isolated (Session::setIsolated): only what stands in one of them is drawn; none, everything
  std::vector<uint32_t> isolated;
  /// The light mix: each light prop's lights at its lamp group's level, what the materials give off at the
  /// glow's (the sky and the sun are the renderer's)
  scene::LightMix mix;
};

/// What the session's draw worker keeps from one draw to the next, read and written there alone: each prop's
/// last flatten (scene::FlatProp), what it was made of, and the bounds of the sets placed. A draw flattens
/// only what changed: a prop as it was is placed anew, a figure posed or reshaped makes the sets that moved.
class DrawCache {
public:
  /// `version` flattened, its props drawn each placed in the world (in their own space where skinned:
  /// FlattenOptions::skinInPlace), sharing with their last flattens what didn't change; its props not drawn
  /// (hidden, or not isolated) keep theirs, for when they are again, as a figure's hidden items do
  std::shared_ptr<scene::RenderScene> flatten(const doc::Scene& version, DrawStats& stats, const DrawOptions& options = {});
  /// `scene`'s bounds, each set's under each transform kept while it is placed alike
  scene::Bounds boundsOf(const scene::RenderScene& scene) { return m_bounds.boundsOf(scene); }
  /// What each prop of `scene` draws, by prop id, as boundsOf() keeps them
  std::map<uint32_t, scene::Bounds> boundsByProp(const scene::RenderScene& scene) {
    return m_bounds.boundsByProp(scene);
  }
  /// Where each prop the last flatten drew starts among its scene's materials (placeProp's), by prop id
  const std::map<uint32_t, uint32_t>& materialBases() const { return m_materialBases; }
  /// Prop `id`'s last flatten (drawn, or kept hidden); none
  std::shared_ptr<const scene::FlatProp> flatOf(uint32_t id) const {
    const auto found = m_props.find(id);
    return found != m_props.end() ? found->second.flat : nullptr;
  }

private:
  /// A prop's flatten and what it was made of: a prop whose model, pose, materials, hair's settling and hidden
  /// items are these takes it whole, placed anew (one with settling hair only where it stood: that settles in
  /// the world)
  struct Entry {
    std::shared_ptr<const scene::FlatProp>    flat;            ///< its last flatten
    std::shared_ptr<const scene::Model>       model;           ///< the model it was flattened from
    scene::NodePose                           pose;            ///< the pose it was flattened in
    std::shared_ptr<const doc::PropMaterials> materials;       ///< held, so the set it draws stays the one it names
    bool                                      settle = false;  ///< its hair settled (doc::Prop::settleHair)
    /// Its worn items' sets and lights it hides (session::hiddenSets, hiddenLights)
    std::vector<uint32_t> hiddenSets, hiddenLights;
  };
  std::map<uint32_t, Entry>    m_props;  // by prop id
  std::map<uint32_t, uint32_t> m_materialBases;
  scene::BoundsCache           m_bounds;
};

}  // namespace fv::session::detail
