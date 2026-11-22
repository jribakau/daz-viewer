#pragma once

#include "engine/scene/model.hpp"
#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <vector>

namespace fv::scene {

/// A prop flattened on its own (flattenProp), kept to be placed in the world (placeProp) and to share what
/// didn't change with its next flatten. Never changed once made, so the draw that made it and the next may
/// read it on any thread.
struct FlatProp {
  /// What one of its vertex sets was made from: its model's set (the object, shared by the models a figure's
  /// reshapes made while it stayed), the joints of its skin that move it, and where they stood then
  struct Set {
    std::shared_ptr<const ModelVertices>         from;    ///< its model's set, the object
    std::shared_ptr<const std::vector<uint16_t>> joints;  ///< jointsUsed's; none for a set without a skin
    std::vector<glm::mat4>                       stood;   ///< `joints`' matrices, in the space it was posed in
    bool settles = false;  ///< its strands settle: posed in the world, and kept only where the prop stood
    /// A worn item's hidden (FlattenOptions::hidden): kept as it was made, for when it shows again, but
    /// not placed (placeProp says it is kept: RenderScene::hidden)
    bool hidden = false;
    /// Hidden and not made (nothing made before stood as it stands): its scene's set an empty stand-in,
    /// never shared
    bool unmade = false;
  };

  /// The prop flattened: in its model's own space when it was flattened skinInPlace (placeProp puts it in the
  /// world), but for what `inWorld` says is there already
  RenderScene scene;
  /// One a placement of `scene`: placed in the world already (each placement, flattened otherwise; a settling
  /// strand set's, which settles where it is)
  std::vector<uint8_t> inWorld;
  /// Its lights stand in the world already (flattened otherwise), not in its model's space
  bool             lightsInWorld = false;
  std::vector<Set> sets;  ///< one a vertex set of `scene`, as its model's
  glm::mat4        toWorld{1.0f};
  bool             skinInPlace = false;
  uint32_t         made        = 0;  ///< its vertex sets made (posed, refined), not shared or its model's own
};

/// Flattens `model` as flatten() does at `toWorld` (FlattenOptions: its materials, its prop, its settling
/// strands; skinInPlace: its skinned sets in its own space, placed as the rest), into a scene of its own,
/// sharing with `last`, its prop's flatten before (none: nothing), each vertex set the model shares with the
/// one `last` was made of, wherever it is among them (an item taken off moves those after it down), and
/// whose joints stand as they stood (a settling set's in the same world): a pose of an arm leaves the hair,
/// and a reshape what it kept, as they were. A set drawn as it is (no skin, no subdivision, no strands) is
/// its model's own, not copied. A hidden set (FlattenOptions::hidden) is never made: kept from `last` where
/// it would come out the same, else an empty stand-in; a hidden light is left out. `model` must be fit
/// (firstProblem).
std::shared_ptr<const FlatProp> flattenProp(const Model&          model,
                                            const NodePose&       pose,
                                            const glm::mat4&      toWorld,
                                            const FlattenOptions& options,
                                            const FlatProp*       last = nullptr);

/// Appends `prop` to `into`, as flatten() appends a model: placed by `toWorld` (but what is in the world
/// already), its vertex sets shared, not copied, its parts, materials and placements numbered on; its hidden
/// sets left out (those made, kept in `into`'s RenderScene::hidden), with their parts and placements
void placeProp(const FlatProp& prop, const glm::mat4& toWorld, RenderScene& into);

/// A scene's bounds in the world (RenderScene::bounds), each vertex set's under each transform it is placed
/// at kept for the next, so a scene that shares sets with the last costs only what is new: a prop moved
/// (its transform's translation alone) none, one turned a pass over its own sets. One thread at a time.
class BoundsCache {
public:
  /// `scene`'s bounds; what it no longer places is forgotten
  Bounds boundsOf(const RenderScene& scene);
  /// What each prop placed in `scene` draws (Placement::prop's), by prop id: boundsOf() a prop at a time,
  /// a part's vertices counted once for each place it stands; what it no longer places is forgotten
  std::map<uint32_t, Bounds> boundsByProp(const RenderScene& scene);

private:
  /// A set's vertices under a transform's linear part, its translation added after (a move costs nothing)
  struct Key {
    const Vertices* set = nullptr;  ///< the set, by its object
    glm::mat3       linear{1.0f};   ///< the transform's linear part
    /// An order of keys, for the map
    bool operator<(const Key& other) const;
  };
  /// A set's bounds under a key's transform, and whether the scene asked for them last
  struct Kept {
    std::weak_ptr<const Vertices> set;           ///< so a set freed since is never taken for another made where it was
    Bounds                        bounds;        ///< its vertices' under the key's linear part, untranslated
    bool                          used = false;  ///< the last scene placed it so: kept for the next
  };
  std::map<Key, Kept> m_kept;
};

}  // namespace fv::scene
