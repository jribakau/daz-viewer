#pragma once

#include "engine/daz/editable.hpp"
#include "engine/daz/library.hpp"

#include <expected>
#include <string>
#include <utility>
#include <vector>

namespace fv::daz {

/// What a DAZ shape preset (a .duf of asset type preset_shape, a character's shape saved alone) sets on
/// the figure it is put on: each of its scene's animations' last key, as DAZ Studio puts a preset on
struct ShapePreset {
  std::vector<std::pair<std::string, float>> dials;  ///< by modifier id ("name://@selection#FBMHeavy:?value")
  /// Its bones' channels ("name://@selection/l_thigh:?rotation/x/value"); a bone of none is the
  /// figure's own, its root ("name://@selection:?scale/general/value")
  std::vector<PoseValue> pose;
  size_t                 unread = 0;  ///< values for what isn't the figure's own (a worn item's), or of a url not read
};

/// Reads the shape preset at library path `file`
/// @return what it sets, or why it can't be read: it isn't in the library, isn't DSON, or sets nothing
std::expected<ShapePreset, std::string> readShapePreset(AssetStore& store, const std::string& file);

}  // namespace fv::daz
