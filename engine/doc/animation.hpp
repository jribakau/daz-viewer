#pragma once

#include "engine/scene/clip.hpp"
#include "engine/scene/transform.hpp"

#include <compare>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace fv::daz {
struct FigureClip;
}

namespace fv::doc {

struct Prop;
struct Scene;

/// A channel of a DAZ figure's bone, as a scene file names it: the bone's id, its motion in daz::Motion's
/// order (a rotation, a translation, a scale) and its axis (0 to 2; 3 a scale's general one)
struct BoneChannel {
  std::string bone;        ///< the bone's id
  uint8_t     motion = 0;  ///< daz::Motion's
  uint8_t     axis   = 0;  ///< 0 to 2 (x, y, z); 3 a scale's general one

  auto operator<=>(const BoneChannel&) const = default;
};

/// A bone's channel at a value: degrees, centimetres, or a scale's factor
struct BoneValue {
  BoneChannel channel;       ///< which
  float       value = 0.0f;  ///< degrees, centimetres, or a scale's factor

  bool operator==(const BoneValue&) const = default;
};

/// A key of a prop's placement: where it stands in its parent at a time
struct PlacementKey {
  float            time = 0.0f;  ///< seconds
  scene::Transform placement;    ///< where it stands in its parent then

  bool operator==(const PlacementKey&) const = default;
};

/// What the user keyed of a prop: where it stands at times, and a DAZ figure's bones' channels, each
/// over time on its own (as DAZ Studio keys a channel)
struct Keys {
  std::vector<PlacementKey>                         placement;  ///< in time order
  std::vector<std::pair<BoneChannel, scene::Curve>> pose;       ///< in the channels' order, each with a key or more

  /// Whether it keys nothing
  bool empty() const { return placement.empty() && pose.empty(); }
  /// Its last key's time; 0 with none
  float end() const;
  /// Every time it has a key at, once (keys within scene::kSameKeyTime of one another once), in order
  std::vector<float> times() const;

  bool operator==(const Keys&) const = default;
};

/// Where `keys` (one or more, in time order) place a prop at `time`: straight from one to the next, turned
/// along the shorter arc; the first before them, the last after
scene::Transform placementAt(std::span<const PlacementKey> keys, float time);

/// `keys` with a key at `time` (taking the place of one within scene::kSameKeyTime of it): of `placement`,
/// unless none, and of each of `pose`'s channels
Keys keyedAt(Keys keys, float time, const std::optional<scene::Transform>& placement, std::span<const BoneValue> pose);
/// `keys` without what it keys at `time`: its placement's key and each channel's there; a channel left
/// with no key goes
Keys withoutKeysAt(Keys keys, float time);
/// `keys` with what it keys at `from` keyed at `to` instead, over what was keyed there
Keys movedKeys(Keys keys, float from, float to);

/// A DAZ animation on a figure (a pose preset whose keys run over time), as the old app played one: its
/// file, read again when a scene file opens (once its figure is); its channels on the figure's bones and
/// dials; where on it the figure stands; and where they stood before it came, which Rest pose and taking
/// it off put back. One not read yet, not found, or a VaM clip has no clip, and moves nothing.
struct FigureAnimation {
  std::string           name;     ///< its file's name, without the extension
  std::string           asset;    ///< its library path (a scene file's `rel`); empty for one outside the library
  std::filesystem::path file;     ///< then its path on disk (a scene file's `path`)
  std::filesystem::path library;  ///< the content folder of its own it was read from; empty: the library's
  std::shared_ptr<const daz::FigureClip> clip;  ///< its channels on the figure, as read (daz/pose_clip.hpp); none yet
  float                                  duration = 0.0f;  ///< seconds, its last key's time
  /// Where on it the figure stands, seconds: where it was put last (a scene file's, a held preset's end,
  /// the timeline's when it moves); the old app kept a time each
  float                                      time = 0.0f;
  std::vector<BoneValue>                     bonesBefore;  ///< each bone channel it moves, as it stood before it came
  std::vector<std::pair<std::string, float>> dialsBefore;  ///< each dial it moves, by the name a scene file gives it
  /// The old app's VaM Timeline clip, which this app doesn't play: kept as the scene file has it
  bool vam = false;
};

/// The clip of a model that plays when its prop says none (Animation::clip): none
inline constexpr int32_t kNoClip = -1;

/// What of a prop moves over time: the clip of its model that plays, a DAZ animation on a figure, and the
/// user's keys. Shared by the versions that have it, as a prop's model is.
struct Animation {
  int32_t clip = 0;  ///< its model's clip that plays (scene::Model::clips), kNoClip for none
  std::shared_ptr<const FigureAnimation> figure;  ///< a DAZ figure's; none
  Keys                                   keys;    ///< the user's

  bool operator==(const Animation&) const = default;
};

/// The clip of `prop`'s model that plays: its animation's choice, its first when it has none; none for a
/// model without clips, or one told none
const scene::Clip* playingClip(const Prop& prop);
/// The DAZ animation that moves `prop`'s figure: one read (FigureAnimation::clip); none
const FigureAnimation* movingFigure(const Prop& prop);
/// Whether anything of `prop` moves over time: a clip that plays, a DAZ animation read, a key
bool animated(const Prop& prop);
/// How long `scene`'s timeline is, seconds: its longest clip that plays, DAZ animation or last key
float timelineEnd(const Scene& scene);

}  // namespace fv::doc
