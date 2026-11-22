#pragma once

#include "engine/daz/editable.hpp"
#include "engine/daz/library.hpp"

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fv::daz {

/// What a DAZ shape or pose preset (a .duf of asset type preset_shape, a character's shape saved alone; or
/// preset_pose) sets on the figure it is put on: each of its scene's animations' last key, as DAZ Studio puts a preset on
struct ShapePreset {
  std::vector<std::pair<std::string, float>> dials;  ///< by modifier id ("name://@selection#FBMHeavy:?value")
  /// Its bones' channels ("name://@selection/l_thigh:?rotation/x/value"); a bone of none is the
  /// figure's own, its root ("name://@selection:?scale/general/value")
  std::vector<PoseValue> pose;
  size_t                 unread = 0;  ///< values for what isn't the figure's own (a worn item's), or of a url not read
  bool                   animated = false;  ///< its keys run over time (an animation's): its last key is what it sets
};

/// What a preset's animation url names on the figure it is put on ("name://@selection/l_thigh:?rotation/x/value",
/// "name://@selection#FBMHeavy:?value", a hierarchical "<node>:<file>#<bone>?<property>"): a bone of it (none:
/// its own bone, its root) or one of its dials, and the property without its "/value"
struct PresetTarget {
  std::string bone;
  std::string modifier;  ///< a dial's id; empty for a bone's channel
  std::string property;  ///< "rotation/x", "scale/general", a dial's "value"
};
/// What `url` names; none for another node's (a worn item's dial) or a url not read
std::optional<PresetTarget> presetTarget(std::string_view url);
/// A bone channel's property ("rotation/x", "scale/general") as its motion and axis; none for anything
/// else (a node's visibility, a light's or a material's channel)
std::optional<std::pair<Motion, int>> boneChannelOf(std::string_view property);

/// Reads the shape or pose preset at library path `file`
/// @return what it sets, or why it can't be read: it isn't in the library, isn't DSON, or sets nothing
std::expected<ShapePreset, std::string> readShapePreset(AssetStore& store, const std::string& file);

}  // namespace fv::daz
