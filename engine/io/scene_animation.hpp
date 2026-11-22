#pragma once

#include "engine/io/scene_file.hpp"
#include "engine/scene/clip.hpp"
#include "engine/scene/playback.hpp"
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
  /// (`before`: bones by "bone/kind/axis", dials by name), which Rest pose and taking it off put back.
  /// A VaM Timeline clip the old app played (its `path` a scene's .json or .var, with the `person` and
  /// `clip` it played) isn't read: it is kept as the file has it.
  struct Figure {
    std::string                                asset;            ///< `rel`; empty for one outside the library
    std::string                                path;             ///< `path`, UTF-8
    float                                      time    = 0.0f;   ///< where on it the figure stood, seconds
    bool                                       playing = false;  ///< whether it played
    std::vector<SceneProp::PoseValue>          bonesBefore;      ///< each bone channel as it stood before it came
    std::vector<std::pair<std::string, float>> dialsBefore;      ///< each dial, by its name, as it stood before
    bool        vam = false;  ///< a VaM Timeline clip: written back as it came, never over
    std::string vamClip;      ///< then the clip's name (`clip`); empty when it gives none

    bool operator==(const Figure&) const = default;
  };
  /// A key of where the prop stands (this app's `keys.placement`)
  struct PlacementKey {
    float            time = 0.0f;  ///< seconds
    scene::Transform placement;    ///< where it stands in its parent then

    bool operator==(const PlacementKey&) const = default;
  };
  /// A bone's channel's keys (this app's `keys.pose`): its value unused
  struct PoseCurve {
    SceneProp::PoseValue         channel;  ///< the bone, its kind and axis
    std::vector<scene::CurveKey> keys;     ///< in time order, one or more

    bool operator==(const PoseCurve&) const = default;
  };

  std::optional<Figure> figure;  ///< a DAZ figure's animation; none
  /// The clip of a model that plays (this app's `model.clip`): its place among its file's animations,
  /// -1 for none; none: its first
  std::optional<int32_t>    clip;
  std::vector<PlacementKey> placementKeys;  ///< in time order
  std::vector<PoseCurve>    poseKeys;       ///< a curve a channel

  /// Whether it keeps nothing
  bool empty() const { return !figure && !clip && placementKeys.empty() && poseKeys.empty(); }
  bool operator==(const SceneAnimation&) const = default;
};

/// The timeline, as this app keeps it (the file's `animation`; the old app kept none, and played the
/// first clip it found): where it is, whether it plays, and how
struct ScenePlayback {
  float time    = 0.0f;                ///< seconds
  bool  playing = false;               ///< whether it played
  float speed   = 1.0f;                ///< times real time
  bool  loop    = true;                ///< whether it starts again at its end
  float fps     = scene::kDefaultFps;  ///< the frames a second a step goes by
  /// Seconds it runs at least while keys move the scene (session::Session::Playback's)
  float length = scene::kDefaultTimeline;

  bool operator==(const ScenePlayback&) const = default;
};

}  // namespace fv::io
