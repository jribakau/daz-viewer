#pragma once

#include "engine/io/scene_file.hpp"
#include "engine/scene/clip.hpp"
#include "engine/scene/transform.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fv::io {

/// What of a prop moves over time, as a scene file keeps it (SceneProp::animation)
struct SceneAnimation {
  /// A DAZ animation on a figure, as the old app kept it (the figure's `animation`): its file by its
  /// library path (`rel`), else by where it is on disk (`path`); where it was (s) and whether it played;
  /// and where the channels it moves stood before it came, where that isn't the pose the figure shows
  /// (`before`: bones by "bone/kind/axis", dials by name), which Rest pose and taking it off put back
  struct Figure {
    std::string                                asset;  ///< `rel`; empty for one outside the library
    std::string                                path;   ///< `path`, UTF-8
    float                                      time    = 0.0f;
    bool                                       playing = false;
    std::vector<SceneProp::PoseValue>          bonesBefore;
    std::vector<std::pair<std::string, float>> dialsBefore;

    bool operator==(const Figure&) const = default;
  };
  /// A key of where the prop stands (this app's `keys.placement`)
  struct PlacementKey {
    float            time = 0.0f;
    scene::Transform placement;

    bool operator==(const PlacementKey&) const = default;
  };
  /// A bone's channel's keys (this app's `keys.pose`): its value unused
  struct PoseCurve {
    SceneProp::PoseValue         channel;
    std::vector<scene::CurveKey> keys;

    bool operator==(const PoseCurve&) const = default;
  };

  std::optional<Figure> figure;
  /// The clip of a model that plays (this app's `model.clip`): its place among its file's animations,
  /// -1 for none; none: its first
  std::optional<int32_t>    clip;
  std::vector<PlacementKey> placementKeys;
  std::vector<PoseCurve>    poseKeys;

  bool empty() const { return !figure && !clip && placementKeys.empty() && poseKeys.empty(); }
  bool operator==(const SceneAnimation&) const = default;
};

/// The timeline, as this app keeps it (the file's `animation`; the old app kept none, and played the
/// first clip it found): where it is, whether it plays, and how
struct ScenePlayback {
  float time    = 0.0f;  ///< seconds
  bool  playing = false;
  float speed   = 1.0f;
  bool  loop    = true;
  float fps     = 30.0f;  ///< the frames a second a step goes by
  /// Seconds it runs at least while keys move the scene (session::Session::Playback's)
  float length = kDefaultLength;

  /// A timeline's length before one is set: a few seconds of motion to key (session::Session::Playback's)
  static constexpr float kDefaultLength = 5.0f;

  bool operator==(const ScenePlayback&) const = default;
};

}  // namespace fv::io
