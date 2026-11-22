#include "engine/doc/animation.hpp"

#include "engine/doc/document.hpp"

#include <algorithm>
#include <cmath>

namespace fv::doc {

namespace {
// Whether two times are one key's
bool sameTime(float a, float b) {
  return std::abs(a - b) <= scene::kSameKeyTime;
}

// The placement key within scene::kSameKeyTime of `time`; end() for none
std::vector<PlacementKey>::iterator placementKeyAt(std::vector<PlacementKey>& keys, float time) {
  return std::ranges::find_if(keys, [time](const PlacementKey& key) { return sameTime(key.time, time); });
}

// `key` into `keys` in time order, over one at its time
void putPlacementKey(std::vector<PlacementKey>& keys, PlacementKey key) {
  if(const auto at = placementKeyAt(keys, key.time); at != keys.end()) {
    at->placement = key.placement;
    return;
  }
  keys.insert(std::ranges::upper_bound(keys, key.time, {}, &PlacementKey::time), std::move(key));
}
}  // namespace

float Keys::end() const {
  float last = placement.empty() ? 0.0f : placement.back().time;
  for(const auto& [channel, curve] : pose)
    last = std::max(last, curve.end());
  return last;
}

std::vector<float> Keys::times() const {
  std::vector<float> all;
  for(const PlacementKey& key : placement)
    all.push_back(key.time);
  for(const auto& [channel, curve] : pose)
    for(const scene::CurveKey& key : curve.keys)
      all.push_back(key.time);
  std::ranges::sort(all);
  std::vector<float> once;
  for(const float time : all)
    if(once.empty() || !sameTime(once.back(), time))
      once.push_back(time);
  return once;
}

scene::Transform placementAt(std::span<const PlacementKey> keys, float time) {
  if(keys.empty())
    return {};
  if(time <= keys.front().time)
    return keys.front().placement;
  if(time >= keys.back().time)
    return keys.back().placement;
  const auto          next = std::ranges::upper_bound(keys, time, {}, &PlacementKey::time);
  const PlacementKey& from = *(next - 1);
  const float         span = next->time - from.time;
  const float         t    = span > 0.0f ? (time - from.time) / span : 0.0f;
  scene::Transform    out;
  out.translation = glm::mix(from.placement.translation, next->placement.translation, t);
  out.scale       = glm::mix(from.placement.scale, next->placement.scale, t);
  out.setRotation(glm::normalize(glm::slerp(from.placement.rotation, next->placement.rotation, t)));
  return out;
}

Keys keyedAt(Keys keys, float time, const std::optional<scene::Transform>& placement, std::span<const BoneValue> pose) {
  if(placement)
    putPlacementKey(keys.placement, {.time = time, .placement = *placement});
  for(const BoneValue& value : pose) {
    auto at = std::ranges::lower_bound(keys.pose, value.channel, {}, &std::pair<BoneChannel, scene::Curve>::first);
    if(at == keys.pose.end() || at->first != value.channel)
      at = keys.pose.insert(at, {value.channel, {}});
    at->second.set(time, value.value);
  }
  return keys;
}

Keys withoutKeysAt(Keys keys, float time) {
  if(const auto at = placementKeyAt(keys.placement, time); at != keys.placement.end())
    keys.placement.erase(at);
  for(auto& [channel, curve] : keys.pose)
    curve.remove(time);
  std::erase_if(keys.pose, [](const auto& entry) { return entry.second.keys.empty(); });
  return keys;
}

Keys movedKeys(Keys keys, float from, float to) {
  if(const auto at = placementKeyAt(keys.placement, from); at != keys.placement.end()) {
    PlacementKey moved = *at;
    keys.placement.erase(at);
    if(const auto there = placementKeyAt(keys.placement, to); there != keys.placement.end())
      keys.placement.erase(there);
    moved.time = to;
    putPlacementKey(keys.placement, std::move(moved));
  }
  for(auto& [channel, curve] : keys.pose)
    curve.move(from, to);
  return keys;
}

const scene::Clip* playingClip(const Prop& prop) {
  if(!prop.model || prop.model->clips.empty())
    return nullptr;
  const int32_t clip = prop.animation ? prop.animation->clip : 0;
  return clip >= 0 && size_t(clip) < prop.model->clips.size() ? &prop.model->clips[size_t(clip)] : nullptr;
}

const FigureAnimation* movingFigure(const Prop& prop) {
  const FigureAnimation* figure = prop.animation ? prop.animation->figure.get() : nullptr;
  return figure && figure->clip ? figure : nullptr;
}

bool animated(const Prop& prop) {
  return playingClip(prop) || movingFigure(prop) || (prop.animation && !prop.animation->keys.empty());
}

float timelineEnd(const Scene& scene) {
  float end = 0.0f;
  for(const Prop& prop : scene.props) {
    if(const scene::Clip* clip = playingClip(prop))
      end = std::max(end, clip->duration());
    if(prop.animation) {
      if(prop.animation->figure)
        end = std::max(end, prop.animation->figure->duration);
      end = std::max(end, prop.animation->keys.end());
    }
  }
  return end;
}

}  // namespace fv::doc
