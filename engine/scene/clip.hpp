#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace fv::scene {

struct Model;
/// How a model's nodes stand: each node's transform in its parent, one a node; none for the model's
/// own (Node::local)
using NodePose = std::vector<glm::mat4>;

/// How near two keys' times are to be the same key, seconds: a millisecond, far below a frame at any
/// rate a timeline plays (a frame at 60 fps is 17 ms), and far above a time's rounding in a scene file
inline constexpr float kSameKeyTime = 1e-3f;

/// A key of a Curve: a value at a time
struct CurveKey {
  float time  = 0.0f;   ///< seconds
  float value = 0.0f;   ///< degrees, centimetres, a factor, a dial's value
  bool  held  = false;  ///< it keeps its value up to the next key (DSON's "constant" interpolation)

  bool operator==(const CurveKey&) const = default;
};

/// A value over time by its keys, in time order: straight from one to the next (DSON's default), a held
/// key keeping its value up to the next; before the first key the first holds, after the last the last
/// (as DAZ Studio holds them). A DAZ animation's channel, and a channel the user keys.
struct Curve {
  std::vector<CurveKey> keys;

  /// Its value at `time`; 0 with no key
  float at(float time) const;
  /// Its last key's time; 0 with no key
  float end() const { return keys.empty() ? 0.0f : keys.back().time; }
  /// `value` at `time`: the key within kSameKeyTime of it takes it, else a new key goes in its place in order
  void set(float time, float value);
  /// Takes off the key within kSameKeyTime of `time`
  /// @return whether there was one
  bool remove(float time);
  /// Moves the key within kSameKeyTime of `from` to `to`, over any key there
  /// @return whether there was one to move
  bool move(float from, float to);

  bool operator==(const Curve&) const = default;
};

/// What a channel of a Clip moves of its node (glTF's animation channel's path)
enum class ClipPath : uint8_t { Translation, Rotation, Scale };
/// How a Clip's channel goes from one key to the next (glTF's sampler's interpolation)
enum class ClipInterpolation : uint8_t {
  Linear,       ///< straight, a rotation along the shorter arc
  Step,         ///< each key's value up to the next
  CubicSpline,  ///< a Hermite spline through the keys, each with its in- and out-tangent
};

/// A node's translation, rotation or scale over time: a glTF animation's channel with its sampler
struct ClipChannel {
  uint32_t           node          = 0;  ///< the model's
  ClipPath           path          = ClipPath::Translation;
  ClipInterpolation  interpolation = ClipInterpolation::Linear;
  std::vector<float> times;  ///< seconds, ascending
  /// One a key: a translation or scale in xyz, a rotation as a quaternion's xyzw; a cubic spline's three
  /// a key, its in-tangent, its value and its out-tangent
  std::vector<glm::vec4> values;
};

/// A model's animation, as a glTF holds one: its channels, from its first key to its last
struct Clip {
  std::string              name;
  std::vector<ClipChannel> channels;
  float                    start = 0.0f;  ///< its first key's time, seconds
  float                    end   = 0.0f;  ///< its last key's

  /// How long it plays, seconds
  float duration() const { return end > start ? end - start : 0.0f; }
};

/// `local` taken apart into the translation, rotation and scale that make it (Transform's order: scaled,
/// then turned, then moved); a mirroring scale's sign on its x
struct NodeRest {
  glm::vec3 translation = glm::vec3(0.0f);
  glm::quat rotation    = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
  glm::vec3 scale       = glm::vec3(1.0f);
};
NodeRest restOf(const glm::mat4& local);

/// `model`'s nodes as `clip` stands them `time` seconds into it (from its first key, held at its last):
/// each node a channel moves at its own translation, rotation and scale with what the channel gives at
/// that time; the rest as the model has them. A channel before its first key holds that key, after its
/// last its last.
NodePose clipPose(const Model& model, const Clip& clip, float time);

}  // namespace fv::scene
