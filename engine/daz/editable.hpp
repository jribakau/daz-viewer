#pragma once

#include "engine/daz/follow.hpp"
#include "engine/daz/formula.hpp"
#include "engine/daz/kept.hpp"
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
  std::string bone;                       ///< its id, or its name
  Motion      motion = Motion::Rotation;  ///< which of its channels: a turn, a move, a scale
  int         axis   = 0;                 ///< 0 to 2, or kGeneralAxis for a general scale
  float       value  = 0.0f;              ///< degrees, centimetres, or a scale's factor
  bool        operator==(const PoseValue&) const = default;
};

/// What shapes and poses a figure: its dials, by name, over its own (its file's: a character's shape);
/// and its bones' channels, over its files'
struct ShapeValues {
  /// The user's dials, by the name a scene file gives each (an item's own "<stem>@<its key>"); a name
  /// the figure hasn't (a product not installed here) is kept as it came, shaping nothing, so a save
  /// writes it back
  DialValues             dials;
  std::vector<PoseValue> pose;  ///< its bones' channels where the scene or a shape preset sets them
  bool                   operator==(const ShapeValues&) const = default;
};

/// A dial's label made from its name, where its file gives none (the old app's prettyLabel): a tool's
/// prefix off ("Genesis9_", "morph_", "blendShape1."), underscores as spaces, a camelCase word split
/// ("Genesis9_BodyHeavy": "Body Heavy"); the name itself when nothing is left
std::string prettyDialLabel(std::string_view name);

/// What a figure's general body sliders say they are (DialInfo::presentation): the old app's, which a
/// figure's own morphs can't give (Genesis 9 has none for the waist), made from its skin and bones
constexpr std::string_view kBodySlider = "Modifier/FvShape";

/// A dial of a figure, as a list of them shows it
struct DialInfo {
  std::string name;               ///< as a scene file names it: DialValues' key
  std::string label;              ///< its channel's label, else its name
  std::string folder;             ///< the product's folder it came from, under Morphs ("Base Pose Head")
  std::string group;              ///< DAZ's parameter group ("/Full Body/People/Feminine"); empty when none
  std::string region;             ///< DAZ's region ("Legs")
  std::string presentation;       ///< DAZ's presentation ("Modifier/Shape"); kBodySlider for a body slider
  float       min       = 0.0f;   ///< its slider's start
  float       max       = 1.0f;   ///< its slider's end
  float       rest      = 0.0f;   ///< where its file stands it untouched
  float       loaded    = 0.0f;   ///< where the figure's file stands it: its value with none of the user's dials
  bool        character = false;  ///< the figure's file sets it (a character's shape), apart from the user's dials
  /// It has deltas or formulas, or stands off 0 untouched (a switch other dials read): one with none
  /// of them moves only an item's copy of it
  bool                     moves = false;
  std::vector<std::string> items;  ///< the worn items with a copy of their own of it, by label ("Genesis 9 Eyes")
};

/// A bone as a reshape posed it: its joint and axes where its shape moved them, and its channels with
/// its formulas taken in (a corrective's twist added to the user's)
struct PosedBone {
  glm::vec3    center      = glm::vec3(0.0f);  ///< centimetres in the figure
  glm::vec3    orientation = glm::vec3(0.0f);  ///< degrees about its rotation order's axes
  BoneChannels channels;
};

struct PoseRig;

/// What made a figure's model as it is (EditableFigure::reshape): its values, and of each mesh it
/// shapes what the next reshape compares, to keep what would come out the same
struct Shape {
  /// Each of the rig's bones as it was posed (EditableFigure::rig's order)
  std::vector<PosedBone> bones;
  ShapeValues            values;
  /// Each of EditableFigure::dials() as applied, its formulas taken in (an expression's controller
  /// moves the dials it drives): one a dial
  std::vector<float> applied;
  /// Each of the figure's own meshes' positions as shaped, centimetres
  std::vector<std::vector<glm::vec3>> meshes;
  /// Each of its own meshes' HD dials, and their weights
  std::vector<std::vector<std::pair<uint32_t, float>>> detail;
  /// Each worn mesh's own copies of the body's dials, then its item's own dials (each by its place in
  /// its Morphs folder's index), and their weights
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
/// the deltas of its Morphs folder's dials (each read the first time it is used, then kept while the
/// figure lives), the formulas between its dials and bones, its rig, what its worn items are fitted by and
/// their own copies of its dials, its SubD refinements and its HD morphs' detail. Never changed once
/// made (what it works out late it keeps behind a once-flag), so every version of the document shares
/// it; any thread may reshape it.
class EditableFigure {
public:
  // A mesh's rest, its texturing and its bones are never changed once read: every figure of the same
  // body that wears it shares them (a wear copies a figure's parts, not a strand hair's points)
  /// A mesh of the figure's own, which its dials shape
  struct OwnMesh {
    uint32_t                                  set = 0;      ///< the model's vertex set
    std::shared_ptr<const PolygonMesh>        mesh;         ///< at rest, centimetres
    std::shared_ptr<const UvSet>              uvs;          ///< what its triangles are textured by; none for none
    size_t                                    groups = 0;   ///< its material groups, a part each
    scene::SharedVector<uint32_t>             strongest;    ///< each position's strongest bone
    std::string                               geometry;     ///< its definition's file and id
    std::shared_ptr<const scene::Subdivision> subdivision;  ///< a SubD mesh's, which its HD dials add detail to
  };
  /// A mesh of what the figure wears, fitted to its shape
  struct WornMesh {
    uint32_t                           set = 0;      ///< the model's vertex set
    std::shared_ptr<const PolygonMesh> mesh;         ///< at rest, centimetres
    std::shared_ptr<const UvSet>       uvs;          ///< what its triangles are textured by; none for none
    size_t                             groups = 0;   ///< its material groups, a part each
    scene::SharedVector<uint32_t>      strongest;    ///< each position's strongest bone, what limb it is bound within
    std::shared_ptr<const Rigidity>    rigidity;     ///< its rigid groups (an eyeball), each moved as one block
    std::string                        morphFolder;  ///< where its own copies of the body's dials would be
    std::string                        geometry;     ///< its definition's file and id
    std::string item;       ///< its node's label ("Genesis 9 Eyes"), as a list of dials says what a dial moves
    uint32_t    owner = 0;  ///< the item it is of (Parts::items)
  };
  /// A channel of the figure's feet an item set as it went on (a heel's pose, the old app's footSet)
  struct FootSet {
    std::string          dial;  ///< a dial's name, as a scene file names it; empty: bone `bone`'s turn about `axis`
    std::string          bone;  ///< the bone's id
    int                  axis  = 0;     ///< 0 to 2
    float                value = 0.0f;  ///< what it set: degrees, or a dial's value
    std::optional<float> before;        ///< what it was; none: as the figure's files stand it
  };
  /// Something the figure wears (a garment, a hair, its eyes): a node of a file put on it with what
  /// hangs under it, and what of the figure's model is its, which taking it off takes out
  struct Item {
    std::string asset;  ///< the library path of the file it was put on from; empty: the figure's own file's
    std::string label;  ///< its node's label ("Genesis 9 Eyes"), as DAZ Studio's Scene pane names it
    std::string node;   ///< its node's name, as a preset names it ("Genesis9Eyes")
    /// What its own dials' names carry after '@' ("Loosen Neck@w3"), unique on the figure: "w<n>" for
    /// the n-th file put on, ".<k>" after it for its k-th item past the first (the old app's)
    std::string              key;
    int64_t                  id   = 0;  ///< its number, unique on the figure ("i:<id>" to the old app); 0 for none
    uint32_t                 file = 0;  ///< the file it came in (Surface::item)
    std::vector<std::string> sources;   ///< its nodes' definitions ("file#id"): the same garment has the same
    /// The dials its file sets on it (a hair's style), by id, where it isn't as their files stand them
    std::vector<std::pair<std::string, float>> own;
    // its share of the figure's model, each in order: what taking it off takes out
    std::vector<uint32_t> sets;       ///< the model's vertex sets that are its meshes
    std::vector<uint32_t> parts;      ///< the model's parts on them
    std::vector<uint32_t> materials;  ///< the model's materials its parts are drawn with: its surfaces
    std::vector<uint32_t> skins;      ///< the model's skins its meshes are posed by
    std::vector<uint32_t> lights;     ///< the model's lights of its nodes (a lantern's)
    /// What putting it on set of the figure's feet (a heel's pose), put back as it was when it comes
    /// off where nothing moved it since
    std::vector<FootSet> feet;
  };
  /// A dial an item brings of its own (a garment's Loosen Neck, a hair's style), named
  /// "<its file's stem>@<the item's key>" as the old app named it in a scene file's morphs
  struct ItemDial {
    std::string name;           ///< "<its file's stem>@<the item's key>": DialValues' key, as a scene file names it
    std::string label;          ///< its channel's label, else one made of its name
    uint32_t    item   = 0;     ///< Parts::items'
    float       min    = 0.0f;  ///< its slider's range
    float       max    = 1.0f;
    float       loaded = 0.0f;  ///< where the item's file stands it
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
    std::vector<Item>                          items;  ///< what it wears, in the order put on
    /// Each of the body's positions' bones (the rig's) and weights: what its body sliders are made from
    scene::SharedVector<std::vector<std::pair<uint32_t, float>>> bodySkin;
  };

  /// Takes what its load read; indexes its Morphs folder (kept by the store), its worn meshes' own
  /// copies of its dials, and adds its body sliders where its body has the bones and dials they need
  EditableFigure(AssetStore& store, Parts parts);
  /// `body` wearing other things: `parts` are its, with other worn meshes, items and items' bones (the
  /// body's meshes and skin the same). Shares what its body made (its dials' index, deltas read, HD
  /// detail, formulas, body sliders, what an item is fitted to), so nothing of it is read or made again.
  EditableFigure(AssetStore& store, const EditableFigure& body, Parts parts);
  EditableFigure(const EditableFigure&)            = delete;  // its formulas point into it
  EditableFigure& operator=(const EditableFigure&) = delete;
  ~EditableFigure();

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
  /// `values` with each dial by the name a scene file gives it; those it hasn't are kept as they are
  /// (they shape nothing, and a save writes them back)
  /// @return the names of those it hasn't
  std::vector<std::string> named(DialValues& values) const;
  /// Where the figure's file stands the dial of `name` (DialValues' key; an item's own dial's, where its
  /// item's file stands it): its value with none of the user's dials; none for a dial it hasn't
  std::optional<float> loadedValue(std::string_view name) const;
  /// The values a reset of every dial takes it to: each of its own (a character's shape) at its file's
  /// rest, the rest as they load
  DialValues restValues() const;
  /// The id of the figure's own bone, its skeleton's root: what a preset's value for the figure moves
  std::string rootBone() const {
    return m_parts.root < m_parts.rig.bones.size() ? m_parts.rig.bones[m_parts.root].id : std::string();
  }
  /// Its rig at rest: its skeleton's bones, then what its items add of their own; the model's node
  /// n + 1 is its bone n
  const Skeleton& rig() const { return m_parts.rig; }
  /// Its own bones as the Pose tab lists them and a click picks them (daz/pose.hpp), made once
  const PoseRig& poseRig() const { return *m_poseRig; }

  /// What it is made of, as its load (or the wear that made it) read it
  const Parts& parts() const { return m_parts; }
  /// What it wears, in the order put on
  const std::vector<Item>& items() const { return m_parts.items; }
  /// The item of that key; none when it wears none
  std::optional<uint32_t> itemOf(std::string_view key) const;
  /// The dials its items bring of their own (a garment's fit, a hair's style), in its items' order; a
  /// scene file's morphs set them by name (ItemDial::name)
  const std::vector<ItemDial>& itemDials() const { return m_itemDials; }
  /// The item dial `name` means: its own name; else, in a file from before items kept their keys
  /// ("<stem>@<a key it had then>"), the one item dial of that stem when only one item has it
  std::optional<uint32_t> findItemDial(std::string_view name) const;
  /// How many times its SubD body is subdivided (what it wears is subdivided as many); 0 for its cage
  int subdivision() const;

private:
  struct Body;  // what its body made, shared by every figure of it that wears other things

  /// Makes what isn't its body's: what its items hold of their own, its dials' names and list, its
  /// items' dials, its own bones as the Pose tab lists them
  void wear(AssetStore& store);

  using Deltas = std::vector<std::pair<uint32_t, glm::vec3>>;

  /// Dial `d`: its Morphs folder's, then its body sliders (m_extra)
  const MorphDial& dial(uint32_t d) const;
  /// The dial `name` means (by the name a scene file gives it, its id, its name or its file's stem, in
  /// any case); none when it has none of that name
  std::optional<uint32_t> find(std::string_view name) const;
  /// The deltas of `dial` (the figure's or an item's copy): read once, then kept while the figure lives
  /// @param read counts a read
  std::expected<std::shared_ptr<const Deltas>, std::string> keptDeltas(AssetStore&          store,
                                                                       const MorphDial&     dial,
                                                                       std::atomic<size_t>& read) const;
  /// The deltas of dial `d`: keptDeltas' (a body slider's, made with it; none for one that has none)
  std::expected<std::shared_ptr<const Deltas>, std::string> deltasOf(AssetStore& store, uint32_t d, std::atomic<size_t>& read) const;
  /// The body at rest as a surface what it wears is bound to, made the first time an item is fitted
  const SurfaceIndex& surface() const;
  /// What worn mesh `w`'s vertices are bound to on the body at rest: the disk cache's, else bound;
  /// kept while the figure lives
  std::shared_ptr<const std::vector<SurfacePoint>> bindingOf(AssetStore& store, size_t w) const;
  /// The body's vertices worn mesh `w` is bound to (`binding`, bindingOf's), each once: what it moves
  /// with; kept while the figure lives
  std::shared_ptr<const std::vector<uint32_t>> cornersOf(size_t w, const std::vector<SurfacePoint>& binding) const;
  /// Worn mesh `w`'s own copy of dial `d` that moves it: one of its vertex count, of a dial for the
  /// body's (or a controller's, whose deltas only the items hold); none when it has none
  const MorphDial* copyFor(size_t w, uint32_t d) const;
  /// The items' own bones' joints bound to the body at rest
  const std::vector<SurfacePoint>& itemJoints() const;
  /// Each dial's name, and the dials a list shows
  void nameDials();
  /// Its items' own dials (itemDials), and what each moves
  void nameItemDials();
  /// Its items' own joint correctives (m_itemCorrectives)
  void findItemCorrectives();

  Parts                       m_parts;
  std::shared_ptr<const Body> m_body;
  std::vector<uint32_t> m_meshDials;  // the dials with deltas (theirs or an item's copy's) that can move: driven, or off 0
  std::vector<uint8_t>     m_copied;  // each dial: a worn mesh has a copy of its own of it that moves it
  std::vector<std::string> m_names;   // each dial's, as a scene file names it
  std::unordered_map<std::string, uint32_t>      m_byName;  // each dial by its scene file name
  std::vector<DialInfo>                          m_listed;
  std::vector<uint32_t>                          m_listedDial;  // each listed one's dial
  std::vector<std::shared_ptr<const MorphIndex>> m_copies;      // each worn mesh's own copies' index; none: none
  std::vector<ItemDial>                          m_itemDials;
  // what each item dial moves: each worn mesh's dial of its own copies' index (m_copies)
  std::vector<std::vector<std::pair<uint32_t, uint32_t>>> m_itemDialMoves;
  // A worn mesh's own joint corrective: a hidden morph of its Morphs folder the figure has no dial of
  // its name for, driven by the figure's bones through its formulas (MUO Sweater's forearm twists)
  struct ItemCorrective {
    uint32_t                               worn = 0;      // its worn mesh
    uint32_t                               dial = 0;      // its dial of that mesh's own copies' index (m_copies)
    ChannelKey                             key  = 0;      // its value's channel
    std::vector<const Formula*>            formulas;      // those that drive it, the index's
    std::optional<std::pair<float, float>> limits;        // what its value is clamped to
    float                                  value = 0.0f;  // its own, until its formulas add to it
  };
  std::vector<ItemCorrective>    m_itemCorrectives;
  std::shared_ptr<const PoseRig> m_poseRig;  // its own bones, as the Pose tab lists them
  // the items' own bones' joints on the body at rest, made the first time they are moved
  mutable std::once_flag            m_jointsOnce;
  mutable std::vector<SurfacePoint> m_itemJoints;
};

}  // namespace fv::daz
