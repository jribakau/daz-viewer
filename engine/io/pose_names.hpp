#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string_view>

namespace fv::io {

/// A pose value's kinds as a scene file names them (a `figure.pose` entry's `kind`: the old app's
/// pose::kindName), in the order of SceneProp::PoseValue::Kind and daz::Motion. A pose copied as text
/// and a pose preset's channels are named so too.
inline constexpr std::array<std::string_view, 3> kPoseKindNames = {"rotation", "translation", "scale"};
/// A pose value's axes as a scene file names them (its `axis`): x, y and z, then a scale's general one
/// (SceneProp::kGeneralScaleAxis, daz::kGeneralAxis)
inline constexpr std::array<std::string_view, 4> kPoseAxisNames = {"x", "y", "z", "general"};

/// The place of `name` among kPoseKindNames; none for a kind that isn't one
constexpr std::optional<int> poseKindOf(std::string_view name) {
  for(size_t k = 0; k < kPoseKindNames.size(); ++k)
    if(kPoseKindNames[k] == name)
      return int(k);
  return std::nullopt;
}
/// The place of `name` among kPoseAxisNames; none for an axis that isn't one
constexpr std::optional<int> poseAxisOf(std::string_view name) {
  for(size_t a = 0; a < kPoseAxisNames.size(); ++a)
    if(kPoseAxisNames[a] == name)
      return int(a);
  return std::nullopt;
}

}  // namespace fv::io
