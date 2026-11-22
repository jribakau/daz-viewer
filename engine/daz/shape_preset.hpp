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
  size_t                 unread   = 0;      ///< values for what isn't the figure's own, or of a url not read
  bool                   animated = false;  ///< its keys run over time (an animation's): its last key is what it sets
  /// Nodes it shows or hides (a geograft's Apply and Remove presets: what it wears, by its node's name or
  /// label), in order
  std::vector<std::pair<std::string, bool>> shown;
  /// A dial of another node's (a worn item's: a hair's style, "name://<node>#<modifier>:?value"), by the
  /// node's name or label and the dial's modifier id
  struct NodeDial {
    std::string node;          ///< the node's name or label ("Lena Hair"), as the url names it
    std::string modifier;      ///< the dial's modifier id ("Style")
    float       value = 0.0f;  ///< what it sets the dial to
  };
  std::vector<NodeDial> nodeDials;  ///< those it sets, in order
};

/// What a preset's animation url names on the figure it is put on ("name://@selection/l_thigh:?rotation/x/value",
/// "name://@selection#FBMHeavy:?value", a hierarchical "<node>:<file>#<bone>?<property>"): a bone of it (none:
/// its own bone, its root) or one of its dials, and the property without its "/value"
struct PresetTarget {
  std::string bone;
  std::string node;      ///< another node's name ("name://<node>...", a worn item's); empty: the figure's
  std::string modifier;  ///< a dial's id; empty for a bone's channel
  std::string property;  ///< "rotation/x", "scale/general", a dial's "value"
};
/// What `url` names (another node's, a worn item's, by its name in `node`); none for a url not read
std::optional<PresetTarget> presetTarget(std::string_view url);
/// A bone channel's property ("rotation/x", "scale/general") as its motion and axis; none for anything
/// else (a node's visibility, a light's or a material's channel)
std::optional<std::pair<Motion, int>> boneChannelOf(std::string_view property);

/// Reads the shape or pose preset at library path `file`
/// @return what it sets, or why it can't be read: it isn't in the library, isn't DSON, or sets nothing
std::expected<ShapePreset, std::string> readShapePreset(AssetStore& store, const std::string& file);

}  // namespace fv::daz
