#pragma once

#include "engine/daz/editable.hpp"
#include "engine/daz/library.hpp"
#include "engine/daz/restyle.hpp"
#include "engine/daz/rig.hpp"
#include "engine/scene/model.hpp"

#include <cstdint>
#include <expected>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace fv::daz {

/// How a DAZ asset is loaded
struct LoadOptions {
  /// The widest a texture is drawn, pixels: a larger one keeps its levels from this size down. DAZ's
  /// skins come at 4096; at 2048 a figure's maps take a quarter of the memory, and a figure filling
  /// a 1080p view shows no difference.
  uint32_t maxTextureSize = 2048;
  /// How many times a SubD geometry (a figure, most clothes) is subdivided, as DAZ Studio subdivides
  /// it for its render: its cage posed, then refined, its HD morphs' detail added at each level made.
  /// 0 draws the cage. Each level has four times the triangles of the one before.
  int subdivision = 0;
  /// Stops the load where it next looks (between its steps, before each file, image or geometry of
  /// a parallel step), which then throws core::Cancelled: its document was left, or the app closes
  std::stop_token stop;
};

/// A DAZ asset as the renderer draws it, and what was left out
struct LoadedAsset {
  scene::Model             model;
  scene::NodePose          pose;   ///< how its nodes stand: its skeleton posed; none when it has none
  std::vector<std::string> notes;  ///< what of it isn't drawn, or couldn't be read, a line each
  size_t shapedBy   = 0;           ///< the morphs that moved its meshes, and its items' own copies of them that did
  size_t fitted     = 0;           ///< the meshes of what it wears fitted to its shape
  size_t detailedBy = 0;           ///< the HD morphs whose detail it is drawn with
  /// The request's dials its figure hasn't (a product not installed here), kept in `shape`'s values as
  /// they came, shaping nothing; a note says so too
  std::vector<std::string> unknownDials;
  /// A figure's (the asset's first figure's) kept to be shaped and posed again, and what its model was
  /// made at (its dials as a scene file names them, its pose); none for an asset with no figure
  std::shared_ptr<const EditableFigure> figure;
  std::shared_ptr<const Shape>          shape;
  /// What its materials are made from, to make them again with other presets without reading it
  /// again (restyle)
  std::shared_ptr<MaterialSource> materials;
  /// The colours the request's worn items were put on in, by their items' keys: the choices'
  /// (scene::MaterialChoices::colors) the model's materials were made with
  std::vector<std::pair<std::string, std::string>> colors;

  /// How long its loading's steps took, milliseconds: what a slow scene's log says it went on
  struct Steps {
    double read   = 0.0;  ///< its files read, its nodes placed, its material presets put on
    double drawn  = 0.0;  ///< its SubD meshes subdivided, its strand hairs drawn as ribbons
    double shaped = 0.0;  ///< its morphs read and added, what it wears fitted, its skeleton posed
    double images = 0.0;  ///< its images decoded, beside the drawing and shaping, which don't wait on them
    double waited = 0.0;  ///< how much longer than its shaping its images took
  };
  Steps steps;
};

/// An item a figure wears, and the material preset chosen for it
struct WornItem {
  std::string asset;  ///< its .duf's library path; a file of several items is read once
  std::string color;  ///< a material preset over it (a hair's colour, brows' tint); empty for its own
  /// The key it is worn under (EditableFigure::Item::key: "w3.1", the third file's second piece); empty
  /// for a new one. Where every item of a file has one, only those pieces of it are put on.
  std::string key;
  std::string label;   ///< its node's label: which piece of its file it is, where it has no key
  int64_t     id = 0;  ///< its number (EditableFigure::Item::id); 0 for a new one
};

/// A DAZ asset to load: what it is, what it wears, and the material presets over it
struct AssetRequest {
  std::string              asset;    ///< the .duf's library path: a figure, a character, a prop
  std::vector<WornItem>    worn;     ///< its eyes, mouth, lashes, brows, clothes and hair
  std::vector<std::string> presets;  ///< material presets over it, in the order they go on (a skin, eyes, makeup)
  std::vector<PoseValue>   pose;     ///< its bones' channels where the scene sets them, over the file's
  /// Its dials the scene sets (an expression), by id, name or file stem, over the file's
  std::vector<std::pair<std::string, float>> morphs;
  /// The presets chosen for it (a scene file's), over those (applyChoices)
  scene::MaterialChoices choices;
  /// A scene file's material edits, by its materials' keys (scene::materialKeys): the maps they swap and
  /// a tint are lowered with them (the rest are the document's to lay over)
  std::vector<std::pair<std::string, scene::MaterialEdits>> edits;
};

/// Where DAZ's own materials for Genesis 9's brows are (Character Addon Loader.dse puts them on what
/// it loads), and the node each is for
constexpr std::string_view kBrowMaterials = "data/Daz 3D/Genesis 9/Base/Tools/Script Loads/Eyebrows/";
constexpr std::string_view kCardBrows     = "G9EyebrowCards";
constexpr std::string_view kFiberBrows    = "G9EyebrowFibers";

/// Loads a DAZ asset and what it wears: each node's geometry with its UV set, as triangles in metres
/// (DSON's are centimetres), a part for each of its material groups with the material the file gives
/// that group, and the images they read, decoded beside each other. What it wears is the request's,
/// then each add-on its character's post-load script loads (Genesis 9's eyes, mouth, tear, lashes and
/// brows) that it doesn't wear or have a node of already, as DAZ Studio puts them on. Material presets
/// go over the materials as DAZ Studio puts them on (applyPreset()): a brow's own (DAZ's for its style), then
/// those a character's post-load script names for each add-on it wears (Genesis 9's eyes, mouth,
/// lashes), each item's colour, then the request's presets, then its choices and the maps its edits
/// swap (applyChoices).
///
/// Every node of the asset's scene is a node of the model's, under its scene parent, at its
/// definition's joint and moved by its channels: a set's props, groups, lights and cameras, each
/// prop's geometry placed at its node; a figure's skeleton (the first figure's is the rig, another's is
/// added beside it), its geometry skinned to it (each vertex by its node weights, its skin's dual
/// quaternion share); what it wears follows the rig's bones of the same name, an item's own bones (a
/// skirt's) hanging from them. Its channels are its bones' (the file's, the
/// request's pose over them) and the dials of the Morphs folder beside its .dsf (the files', the
/// request's morphs over them), each with every formula that drives it: the dials' deltas shape its
/// meshes, their formulas move its joints and correct its pose. What it wears is fitted to that shape
/// as DAZ Studio's auto-follow fits it: by its own copies of the dials where it has them, else as the
/// body under it moves (each vertex bound to the closest point of the body at rest, of its own limb),
/// a rigid group (an eyeball) as one block. A SubD geometry is subdivided `options.subdivision` times
/// as DAZ Studio subdivides it (daz::subdivide), once posed (scene::Subdivision), with the detail of
/// its HD morphs. Its shaping is an EditableFigure's (LoadedAsset::figure, kept for a figure), which shapes
/// it again at other dials without reading it again. Not yet: props' nodes' own transforms.
/// @return the model, or why the asset couldn't be loaded; a worn item or a preset that can't be is a note
[[nodiscard]] std::expected<LoadedAsset, std::string> loadAsset(AssetStore&         store,
                                                                const AssetRequest& request,
                                                                const LoadOptions&  options = {});

}  // namespace fv::daz
