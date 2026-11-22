#pragma once

#include "engine/doc/document.hpp"
#include "engine/scene/flat_prop.hpp"
#include "engine/scene/scene.hpp"

#include <cstdint>
#include <map>
#include <memory>

/// What the session's draws make of a version of the document on its draw worker (session_draw.cpp)
namespace fv::session::detail {

/// What a draw's flatten did, for the log
struct DrawStats {
  double   flattenMs = 0;  ///< flattening and placing the version's props, and their bounds
  uint32_t sets      = 0;  ///< the vertex sets drawn
  uint32_t setsMade  = 0;  ///< of those, made (posed, refined) rather than shared with a flatten before
};

/// What the session's draw worker keeps from one draw to the next, read and written there alone: each prop's
/// last flatten (scene::FlatProp), what it was made of, and the bounds of the sets placed. A draw flattens
/// only what changed: a prop as it was is placed anew, a figure posed or reshaped makes the sets that moved.
class DrawCache {
public:
  /// `version` flattened, its props drawn each placed in the world (in their own space where skinned:
  /// FlattenOptions::skinInPlace), sharing with their last flattens what didn't change; its props not drawn
  /// (hidden) keep theirs, for when they are again
  std::shared_ptr<scene::RenderScene> flatten(const doc::Scene& version, DrawStats& stats);
  /// `scene`'s bounds, each set's under each transform kept while it is placed alike
  scene::Bounds boundsOf(const scene::RenderScene& scene) { return m_bounds.boundsOf(scene); }

private:
  /// A prop's flatten and what it was made of: a prop whose model, pose, materials and hair's settling are
  /// these takes it whole, placed anew (one with settling hair only where it stood: that settles in the world)
  struct Entry {
    std::shared_ptr<const scene::FlatProp>    flat;            ///< its last flatten
    std::shared_ptr<const scene::Model>       model;           ///< the model it was flattened from
    scene::NodePose                           pose;            ///< the pose it was flattened in
    std::shared_ptr<const doc::PropMaterials> materials;       ///< held, so the set it draws stays the one it names
    bool                                      settle = false;  ///< its hair settled (doc::Prop::settleHair)
  };
  std::map<uint32_t, Entry> m_props;  // by prop id
  scene::BoundsCache        m_bounds;
};

}  // namespace fv::session::detail
