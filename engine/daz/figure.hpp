#pragma once

#include "engine/daz/library.hpp"
#include "engine/daz/rig.hpp"
#include "engine/scene/model.hpp"

#include <cstdint>
#include <expected>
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
};

/// A DAZ asset as the renderer draws it, and what was left out
struct LoadedAsset {
  scene::Model             model;
  scene::NodePose          pose;   ///< how its nodes stand: its skeleton posed; none when it has none
  std::vector<std::string> notes;  ///< what of it isn't drawn, or couldn't be read, a line each
  size_t shapedBy = 0;             ///< the morphs that moved its meshes, and its items' own copies of them that did
  size_t fitted   = 0;             ///< the meshes of what it wears fitted to its shape
};

/// A value a scene sets on a bone's channel (a scene file's pose)
struct PoseValue {
  std::string bone;  ///< its id, or its name
  Motion      motion = Motion::Rotation;
  int         axis   = 0;  ///< 0 to 2, or kGeneralAxis for a general scale
  float       value  = 0.0f;
};

/// An item a figure wears, and the material preset chosen for it
struct WornItem {
  std::string asset;  ///< its .duf's library path; a file of several items is read once
  std::string color;  ///< a material preset over it (a hair's colour, brows' tint); empty for its own
};

/// A DAZ asset to load: what it is, what it wears, and the material presets over it
struct AssetRequest {
  std::string              asset;    ///< the .duf's library path: a figure, a character, a prop
  std::vector<WornItem>    worn;     ///< its eyes, mouth, lashes, brows, clothes and hair
  std::vector<std::string> presets;  ///< material presets over it, in the order they go on (a skin, eyes, makeup)
  std::vector<PoseValue>   pose;     ///< its bones' channels where the scene sets them, over the file's
  /// Its dials the scene sets (an expression), by id, name or file stem, over the file's
  std::vector<std::pair<std::string, float>> morphs;
};

/// Where DAZ's own materials for Genesis 9's brows are (Character Addon Loader.dse puts them on what
/// it loads), and the node each is for
constexpr std::string_view kBrowMaterials = "data/Daz 3D/Genesis 9/Base/Tools/Script Loads/Eyebrows/";
constexpr std::string_view kCardBrows     = "G9EyebrowCards";
constexpr std::string_view kFiberBrows    = "G9EyebrowFibers";

/// Loads a DAZ asset and what it wears: each node's geometry with its UV set, as triangles in metres
/// (DSON's are centimetres), a part for each of its material groups with the material the file gives
/// that group, and the images they read, decoded beside each other. Material presets go over the
/// materials as DAZ Studio puts them on (applyPreset()): a brow's own (DAZ's for its style), then
/// those a character's post-load script names for each add-on it wears (Genesis 9's eyes, mouth,
/// lashes), each item's colour, then the request's presets.
///
/// A figure's skeleton is the model's nodes, its geometry skinned to them (each vertex by its node
/// weights, its skin's dual quaternion share); what it wears follows its bones of the same name, an
/// item's own bones (a skirt's) hanging from them. Its channels are its bones' (the file's, the
/// request's pose over them) and the dials of the Morphs folder beside its .dsf (the files', the
/// request's morphs over them), each with every formula that drives it: the dials' deltas shape its
/// meshes, their formulas move its joints and correct its pose. What it wears is fitted to that shape
/// as DAZ Studio's auto-follow fits it: by its own copies of the dials where it has them, else as the
/// body under it moves (each vertex bound to the closest point of the body at rest, of its own limb),
/// a rigid group (an eyeball) as one block. Not yet: subdivision, and props' nodes' own transforms.
/// @return the model, or why the asset couldn't be loaded; a worn item or a preset that can't be is a note
[[nodiscard]] std::expected<LoadedAsset, std::string> loadAsset(AssetStore&         store,
                                                                const AssetRequest& request,
                                                                const LoadOptions&  options = {});

}  // namespace fv::daz
