#pragma once

#include "engine/daz/follow.hpp"
#include "engine/daz/formula.hpp"
#include "engine/daz/library.hpp"
#include "engine/daz/mesh.hpp"
#include "engine/daz/morph.hpp"
#include "engine/daz/rig.hpp"
#include "engine/scene/model.hpp"

#include <glm/glm.hpp>

#include <atomic>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fv::daz {

/// A figure's dials by the name a scene file gives each (its figure's `morphs`)
using DialValues = std::map<std::string, float, std::less<>>;

/// A value a scene sets on a bone's channel (a scene file's pose)
struct PoseValue {
  std::string bone;  ///< its id, or its name
  Motion      motion                             = Motion::Rotation;
  int         axis                               = 0;  ///< 0 to 2, or kGeneralAxis for a general scale
  float       value                              = 0.0f;
  bool        operator==(const PoseValue&) const = default;
};

/// What shapes and poses a figure: its dials, by name, over its own (its file's: a character's shape);
/// and its bones' channels, over its files'
struct ShapeValues {
  DialValues             dials;
  std::vector<PoseValue> pose;
  bool                   operator==(const ShapeValues&) const = default;
};

/// What a figure's general body sliders say they are (DialInfo::presentation): the old app's, which a
/// figure's own morphs can't give (Genesis 9 has none for the waist), made from its skin and bones
constexpr std::string_view kBodySlider = "Modifier/FvShape";

/// A dial of a figure, as a list of them shows it
struct DialInfo {
  std::string name;              ///< as a scene file names it: DialValues' key
  std::string label;             ///< its channel's label, else its name
  std::string folder;            ///< the product's folder it came from, under Morphs ("Base Pose Head")
  std::string group;             ///< DAZ's parameter group ("/Full Body/People/Feminine"); empty when none
  std::string region;            ///< DAZ's region ("Legs")
  std::string presentation;      ///< DAZ's presentation ("Modifier/Shape"); kBodySlider for a body slider
  float       min       = 0.0f;  ///< its slider's range
  float       max       = 1.0f;
  float       rest      = 0.0f;    ///< where its file stands it untouched
  float       loaded    = 0.0f;    ///< where the figure's file stands it: its value with none of the user's dials
  bool        character = false;   ///< the figure's file sets it (a character's shape), apart from the user's dials
  bool        moves     = false;   ///< it has deltas or formulas: one with neither moves only an item's copy of it
  std::vector<std::string> items;  ///< the worn items with a copy of their own of it, by name
};

/// What made a figure's model as it is (EditableFigure::reshape): its values, and of each mesh it
/// shapes what the next reshape compares, to keep what would come out the same
struct Shape {
  ShapeValues values;
  /// Each of EditableFigure::dials() as applied, its formulas taken in (an expression's controller
  /// moves the dials it drives): one a dial
  std::vector<float> applied;
  /// Each of the figure's own meshes' positions as shaped, centimetres
  std::vector<std::vector<glm::vec3>> meshes;
  /// Each of its own meshes' HD dials, and their weights
  std::vector<std::vector<std::pair<uint32_t, float>>> detail;
  /// Each worn mesh's own copies of the body's dials (by their place in its Morphs folder's index), and
  /// their weights
  std::vector<std::vector<std::pair<uint32_t, float>>> own;
};

/// A figure reshaped: its model and pose, and the shape they were made at
struct Reshaped {
  scene::Model                 model;
  scene::NodePose              pose;
  std::shared_ptr<const Shape> shape;
  std::vector<std::string>     notes;         ///< what couldn't be read or found, a line each
  size_t                       shapedBy = 0;  ///< the morphs that moved its meshes, and items' copies of them that did
  size_t                       fitted   = 0;  ///< the meshes of what it wears fitted to its shape
  size_t                       detailedBy = 0;  ///< the HD morphs whose detail it is drawn with
  size_t                       kept       = 0;  ///< its meshes the shape before had made as they come out, shared
  size_t                       read       = 0;  ///< the dials whose deltas were read for it, first used

  /// How long its steps took, milliseconds: what a slow reshape's log says it went on
  struct Steps {
    double channels = 0.0;  ///< its formulas evaluated, the dials that move found
    double read     = 0.0;  ///< their deltas read, those not read before
    double shaped   = 0.0;  ///< its own meshes shaped, their HD detail made
    double fitted   = 0.0;  ///< what it wears fitted
    double posed    = 0.0;  ///< its joints moved, its pose made
  };
  Steps steps;
};

/// A DAZ figure kept to be shaped and posed again without reading its files again: its meshes at rest,
/// the deltas of its Morphs folder's dials (each read the first time it is used, then kept by the
/// store), the formulas between its dials and bones, its rig, what its worn items are fitted by and
/// their own copies of its dials, its SubD refinements and its HD morphs' detail. Never changed once
/// made (what it works out late it keeps behind a once-flag), so every version of the document shares
/// it; any thread may reshape it.
class EditableFigure {
public:
  /// A mesh of the figure's own, which its dials shape
  struct OwnMesh {
    uint32_t                                  set = 0;  ///< the model's vertex set
    PolygonMesh                               mesh;     ///< at rest, centimetres
    std::optional<UvSet>                      uvs;
    size_t                                    groups = 0;
    std::vector<uint32_t>                     strongest;    ///< each position's strongest bone
    std::string                               geometry;     ///< its definition's file and id
    std::shared_ptr<const scene::Subdivision> subdivision;  ///< a SubD mesh's, which its HD dials add detail to
  };
  /// A mesh of what the figure wears, fitted to its shape
  struct WornMesh {
    uint32_t                set = 0;
    PolygonMesh             mesh;  ///< at rest, centimetres
    std::optional<UvSet>    uvs;
    size_t                  groups = 0;
    std::vector<uint32_t>   strongest;
    std::optional<Rigidity> rigidity;
    std::string             morphFolder;  ///< where its own copies of the body's dials would be
    std::string             geometry;
    std::string             item;  ///< its node's name, as a list of dials says what a dial moves
  };
  /// What a figure is made of, as its load read it
  struct Parts {
    Skeleton                                   rig;          ///< at rest, its bones' channels as its files set them
    uint32_t                                   root = 0;     ///< the figure's own bone: its skeleton's root
    std::vector<uint32_t>                      itemBones;    ///< what its items add of their own (a skirt's)
    std::string                                morphFolder;  ///< its Morphs folder; empty for none
    std::vector<std::pair<std::string, float>> own;          ///< the dials its file sets, by id: a character's shape
    std::vector<OwnMesh>                       meshes;       ///< its body first
    std::vector<WornMesh>                      worn;
    /// Each of the body's positions' bones (the rig's) and weights: what its body sliders are made from
    std::vector<std::vector<std::pair<uint32_t, float>>> bodySkin;
  };

  /// Takes what its load read; indexes its Morphs folder (kept by the store), its worn meshes' own
  /// copies of its dials, and adds its body sliders where its body has the bones and dials they need
  EditableFigure(AssetStore& store, Parts parts);
  EditableFigure(const EditableFigure&)            = delete;  // its formulas point into it
  EditableFigure& operator=(const EditableFigure&) = delete;

  /// The figure at `values`, over `current` (its model as it stands, for what reshaping doesn't make:
  /// materials, images, what isn't shaped), and `made` (the shape `current` was made at; none: made
  /// anew). Each mesh it shapes is made from rest; one that comes out as `made` had it is `current`'s,
  /// shared. Reads what it hasn't yet (a dial's deltas, an HD morph, an item's binding), beside each
  /// other on the background threads; `stop` stops it between its steps (core::Cancelled).
  Reshaped reshape(AssetStore&         store,
                   const ShapeValues&  values,
                   const scene::Model& current,
                   const Shape*        made = nullptr,
                   std::stop_token     stop = {}) const;

  /// Its dials a list shows, in its index's order then its body sliders: not its joint correctives,
  /// nor what its files say isn't a dial (hidden, an alias, a corrective, under /Hidden)
  const std::vector<DialInfo>& dials() const { return m_listed; }
  /// The name a scene file gives the dial `name` means (by its id, its name or its file's stem, in any
  /// case); empty when it has none of that name
  std::string nameOf(std::string_view name) const;
  /// `values` with each dial by the name a scene file gives it, and those it hasn't left out
  /// @return their names
  std::vector<std::string> named(DialValues& values) const;
  /// Where the figure's file stands the dial of `name` (DialValues' key): its value with none of the
  /// user's dials; none for a dial it hasn't
  std::optional<float> loadedValue(std::string_view name) const;
  /// The values a reset of every dial takes it to: each of its own (a character's shape) at its file's
  /// rest, the rest as they load
  DialValues restValues() const;
  /// The id of the figure's own bone, its skeleton's root: what a preset's value for the figure moves
  std::string rootBone() const {
    return m_parts.root < m_parts.rig.bones.size() ? m_parts.rig.bones[m_parts.root].id : std::string();
  }

private:
  using Deltas = std::vector<std::pair<uint32_t, glm::vec3>>;

  const MorphDial&        dial(uint32_t d) const;
  std::optional<uint32_t> find(std::string_view name) const;
  /// The deltas of dial `d`: read once, then kept by the store (a body slider's, made with it)
  /// @param read counts a read
  std::expected<std::shared_ptr<const Deltas>, std::string> deltasOf(AssetStore& store, uint32_t d, std::atomic<size_t>& read) const;
  /// The body at rest as a surface what it wears is bound to, made the first time an item is fitted
  const SurfaceIndex& surface() const;
  /// What worn mesh `w`'s vertices are bound to on the body at rest: the store's, else bound and kept
  std::shared_ptr<const std::vector<SurfacePoint>> bindingOf(AssetStore& store, size_t w) const;
  /// The body's vertices worn mesh `w` is bound to (`binding`, bindingOf's), each once: what it moves
  /// with; kept by the store
  std::shared_ptr<const std::vector<uint32_t>> cornersOf(AssetStore& store, size_t w, const std::vector<SurfacePoint>& binding) const;
  /// The items' own bones' joints bound to the body at rest
  const std::vector<SurfacePoint>& itemJoints() const;
  /// Each dial's name, and the dials a list shows
  void nameDials();

  Parts                                          m_parts;
  std::shared_ptr<const MorphIndex>              m_index;        // its Morphs folder's; none without one
  std::vector<MorphDial>                         m_extra;        // its body sliders, numbered after the index's dials
  std::vector<std::shared_ptr<const Deltas>>     m_extraDeltas;  // a body slider's deltas, one an extra
  std::vector<Formula>                           m_formulas;     // its body sliders' formulas
  ChannelGraph                                   m_graph;        // every formula, limit and own value
  std::vector<uint32_t>                          m_meshDials;  // the dials with deltas that can move: driven, or off 0
  std::vector<std::string>                       m_names;      // each dial's, as a scene file names it
  std::unordered_map<std::string, uint32_t>      m_byName;     // each dial by its scene file name
  std::vector<DialInfo>                          m_listed;
  std::vector<uint32_t>                          m_listedDial;  // each listed one's dial
  std::vector<std::shared_ptr<const MorphIndex>> m_copies;      // each worn mesh's own copies' index; none: none
  // what fitting needs, made the first time something is fitted
  mutable std::once_flag                m_surfaceOnce;
  mutable std::vector<Limb>             m_bodyLimbs;
  mutable std::vector<glm::uvec3>       m_triangles;
  mutable std::unique_ptr<SurfaceIndex> m_surface;
  mutable std::once_flag                m_jointsOnce;
  mutable std::vector<SurfacePoint>     m_itemJoints;
};

}  // namespace fv::daz
