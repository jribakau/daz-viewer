#include "engine/scene/clip.hpp"

#include "engine/scene/model.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <optional>

namespace fv::scene {

namespace {
// A column this short has no scale to divide out (a node squashed flat): it is left as it is
constexpr float kLeastScale = 1e-12f;

// The key at or within kSameKeyTime of `time`; none when there is none
std::optional<size_t> keyAt(const std::vector<CurveKey>& keys, float time) {
  const auto near = std::ranges::min_element(keys, {}, [time](const CurveKey& key) { return std::abs(key.time - time); });
  if(near == keys.end() || std::abs(near->time - time) > kSameKeyTime)
    return std::nullopt;
  return size_t(near - keys.begin());
}

// Where `time` falls among `times` (ascending): the key at or before it and how far it is to the next,
// 0 to 1; the first key before them, the last after
struct Between {
  size_t from     = 0;
  size_t to       = 0;
  float  t        = 0.0f;
  float  interval = 0.0f;  // seconds from `from` to `to`
};
Between between(const std::vector<float>& times, float time) {
  if(times.empty() || time <= times.front())
    return {};
  if(time >= times.back())
    return {.from = times.size() - 1, .to = times.size() - 1};
  const size_t to       = size_t(std::ranges::upper_bound(times, time) - times.begin());
  const size_t from     = to - 1;
  const float  interval = times[to] - times[from];
  return {.from = from, .to = to, .t = interval > 0.0f ? (time - times[from]) / interval : 0.0f, .interval = interval};
}

// glTF's cubic Hermite spline from value v0 (out-tangent b) to v1 (in-tangent a), the tangents scaled by
// the interval between the keys
glm::vec4 hermite(const glm::vec4& v0, const glm::vec4& b, const glm::vec4& a, const glm::vec4& v1, float t, float interval) {
  const float t2 = t * t, t3 = t2 * t;
  return (2.0f * t3 - 3.0f * t2 + 1.0f) * v0 + interval * (t3 - 2.0f * t2 + t) * b + (-2.0f * t3 + 3.0f * t2) * v1
         + interval * (t3 - t2) * a;
}

glm::quat quatOf(const glm::vec4& xyzw) {
  return glm::quat(xyzw.w, xyzw.x, xyzw.y, xyzw.z);
}

// A channel's value at `time` (a quaternion's xyzw for a rotation); none for one whose keys and values
// don't agree
std::optional<glm::vec4> valueAt(const ClipChannel& channel, float time) {
  const size_t keys      = channel.times.size();
  const bool   spline    = channel.interpolation == ClipInterpolation::CubicSpline;
  const size_t perKey    = spline ? 3 : 1;
  const size_t valueSlot = spline ? 1 : 0;  // a spline's key: its in-tangent, its value, its out-tangent
  if(keys == 0 || channel.values.size() != keys * perKey)
    return std::nullopt;
  const Between   at    = between(channel.times, time);
  const glm::vec4 from  = channel.values[at.from * perKey + valueSlot];
  const glm::vec4 to    = channel.values[at.to * perKey + valueSlot];
  const bool      level = at.from == at.to;
  switch(channel.interpolation) {
    case ClipInterpolation::Step:
      return from;
    case ClipInterpolation::Linear:
      if(level)
        return from;
      if(channel.path == ClipPath::Rotation) {
        const glm::quat q = glm::normalize(glm::slerp(quatOf(from), quatOf(to), at.t));
        return glm::vec4(q.x, q.y, q.z, q.w);
      }
      return glm::mix(from, to, at.t);
    case ClipInterpolation::CubicSpline: {
      if(level)
        return from;
      const glm::vec4 out = channel.values[at.from * perKey + 2];
      const glm::vec4 in  = channel.values[at.to * perKey];
      glm::vec4       v   = hermite(from, out, in, to, at.t, at.interval);
      if(channel.path == ClipPath::Rotation) {
        const glm::quat q = glm::normalize(quatOf(v));
        v                 = glm::vec4(q.x, q.y, q.z, q.w);
      }
      return v;
    }
  }
  return std::nullopt;
}
}  // namespace

float Curve::at(float time) const {
  if(keys.empty())
    return 0.0f;
  if(time <= keys.front().time)
    return keys.front().value;
  if(time >= keys.back().time)
    return keys.back().value;
  const auto      next = std::ranges::upper_bound(keys, time, {}, &CurveKey::time);
  const CurveKey& from = *(next - 1);
  const float     span = next->time - from.time;
  if(from.held || span <= 0.0f)
    return from.value;
  return from.value + (next->value - from.value) * ((time - from.time) / span);
}

void Curve::set(float time, float value) {
  if(const auto at = keyAt(keys, time)) {
    keys[*at].value = value;
    return;
  }
  const auto next = std::ranges::upper_bound(keys, time, {}, &CurveKey::time);
  keys.insert(next, {.time = time, .value = value});
}

bool Curve::remove(float time) {
  const auto at = keyAt(keys, time);
  if(!at)
    return false;
  keys.erase(keys.begin() + std::ptrdiff_t(*at));
  return true;
}

bool Curve::move(float from, float to) {
  const auto at = keyAt(keys, from);
  if(!at)
    return false;
  CurveKey moved = keys[*at];
  keys.erase(keys.begin() + std::ptrdiff_t(*at));
  if(const auto there = keyAt(keys, to))
    keys.erase(keys.begin() + std::ptrdiff_t(*there));
  moved.time = to;
  keys.insert(std::ranges::upper_bound(keys, to, {}, &CurveKey::time), moved);
  return true;
}

NodeRest restOf(const glm::mat4& local) {
  NodeRest  rest{.translation = glm::vec3(local[3])};
  glm::mat3 turn(local);
  for(glm::length_t c = 0; c < 3; ++c) {
    rest.scale[c] = glm::length(turn[c]);
    if(rest.scale[c] > kLeastScale)
      turn[c] /= rest.scale[c];
  }
  // a mirror: its sign on x, so what is left is a turn
  if(glm::determinant(turn) < 0.0f) {
    rest.scale.x = -rest.scale.x;
    turn[0]      = -turn[0];
  }
  rest.rotation = glm::normalize(glm::quat_cast(turn));
  return rest;
}

NodePose clipPose(const Model& model, const Clip& clip, float time) {
  NodePose pose(model.nodes.size());
  for(size_t i = 0; i < model.nodes.size(); ++i)
    pose[i] = model.nodes[i].local;
  // each node a channel moves, from its rest, then made again from its parts
  std::vector<int32_t>  slot(model.nodes.size(), -1);
  std::vector<NodeRest> moved;
  std::vector<uint32_t> nodes;
  const float           at = clip.start + std::clamp(time, 0.0f, clip.duration());
  for(const ClipChannel& channel : clip.channels) {
    if(channel.node >= model.nodes.size())
      continue;
    const std::optional<glm::vec4> value = valueAt(channel, at);
    if(!value)
      continue;
    int32_t& s = slot[channel.node];
    if(s < 0) {
      s = int32_t(moved.size());
      moved.push_back(restOf(model.nodes[channel.node].local));
      nodes.push_back(channel.node);
    }
    NodeRest& node = moved[size_t(s)];
    switch(channel.path) {
      case ClipPath::Translation:
        node.translation = glm::vec3(*value);
        break;
      case ClipPath::Rotation:
        node.rotation = glm::normalize(quatOf(*value));
        break;
      case ClipPath::Scale:
        node.scale = glm::vec3(*value);
        break;
    }
  }
  for(size_t k = 0; k < nodes.size(); ++k) {
    const NodeRest& node = moved[k];
    pose[nodes[k]]       = glm::translate(glm::mat4(1.0f), node.translation) * glm::mat4_cast(node.rotation)
                           * glm::scale(glm::mat4(1.0f), node.scale);
  }
  return pose;
}

}  // namespace fv::scene
