#include "engine/io/scene_animation_json.hpp"

#include "engine/io/pose_names.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>

namespace fv::io::animation {

namespace {
// where a prop's animation is kept: the old app's on a figure, and this app's own
constexpr char kFigure[]    = "figure";
constexpr char kAnimation[] = "animation";
constexpr char kModel[]     = "model";
constexpr char kClip[]      = "clip";
constexpr char kKeys[]      = "keys";
// a DAZ animation's fields, as the old app's sceneFile.ts names them
constexpr char kRel[]     = "rel";
constexpr char kPath[]    = "path";
constexpr char kTime[]    = "time";
constexpr char kPlaying[] = "playing";
constexpr char kBefore[]  = "before";
constexpr char kBones[]   = "bones";
constexpr char kDials[]   = "dials";
// a key's and a curve's fields, this app's own
constexpr char kPlacement[] = "placement";
constexpr char kPose[]      = "pose";
constexpr char kBone[]      = "bone";
constexpr char kKind[]      = "kind";
constexpr char kAxis[]      = "axis";
constexpr char kHeld[]      = "constant";  // a held key's third element, as DSON names it
// the timeline's fields
constexpr char kSpeed[]  = "speed";
constexpr char kLoop[]   = "loop";
constexpr char kFps[]    = "fps";
constexpr char kLength[] = "length";
// what a prop's transform is kept as (scene_file.cpp's): its move, its rotation's quaternion x y z w, its
// angles, its scale
constexpr char kMove[]   = "t";
constexpr char kTurn[]   = "r";
constexpr char kAngles[] = "e";
constexpr char kScale[]  = "s";
// The places a value is kept to (the old app's five, std::round(value * 1e5) / 1e5), and a DAZ animation's
// time's (the old app's three)
constexpr double kValuePlaces = 1e5;
constexpr double kTimePlaces  = 1e3;
// The slowest and fastest a timeline plays, and the fewest and most frames a second it steps by: a file's
// outside them is held to them
constexpr float kSlowest = 0.01f, kFastest = 100.0f;
constexpr float kFewestFps = 1.0f, kMostFps = 240.0f;
// The shortest and longest a timeline's length is kept, seconds: a frame at the fastest rate, an hour
constexpr float kShortestLength = 1.0f / kMostFps, kLongestLength = 3600.0f;

const Json* member(const Json& object, std::string_view key) {
  if(!object.is_object())
    return nullptr;
  const auto found = object.find(key);
  return found == object.end() ? nullptr : &*found;
}

std::optional<float> numberOf(const Json* value) {
  if(!value || !value->is_number())
    return std::nullopt;
  const double number = value->get<double>();
  return std::isfinite(number) ? std::optional(float(number)) : std::nullopt;
}

std::string stringOf(const Json* value) {
  return value && value->is_string() ? value->get<std::string>() : std::string();
}

std::optional<bool> boolOf(const Json* value) {
  return value && value->is_boolean() ? std::optional(value->get<bool>()) : std::nullopt;
}

// The object `record[key]`, made an object if it is anything else
Json& objectIn(Json& record, const char* key) {
  Json& at = record[key];
  if(!at.is_object())
    at = Json::object();
  return at;
}

double rounded(float value, double places) {
  return std::round(double(value) * places) / places;
}

std::optional<glm::vec3> vec3Of(const Json* value) {
  if(!value || !value->is_array() || value->size() != 3)
    return std::nullopt;
  glm::vec3 out(0.0f);
  for(glm::length_t i = 0; i < 3; ++i) {
    const auto n = numberOf(&(*value)[size_t(i)]);
    if(!n)
      return std::nullopt;
    out[i] = *n;
  }
  return out;
}

Json vec3Json(const glm::vec3& v) {
  return Json::array({rounded(v.x, kValuePlaces), rounded(v.y, kValuePlaces), rounded(v.z, kValuePlaces)});
}

// A placement key ({time, t, r, e, s}): its rotation's quaternion, its angles where they agree with it
std::optional<SceneAnimation::PlacementKey> placementKeyOf(const Json& entry) {
  const auto time = numberOf(member(entry, kTime));
  if(!time || *time < 0.0f)
    return std::nullopt;
  SceneAnimation::PlacementKey key{.time = *time};
  key.placement.translation = vec3Of(member(entry, kMove)).value_or(glm::vec3(0.0f));
  key.placement.scale       = vec3Of(member(entry, kScale)).value_or(glm::vec3(1.0f));
  if(const Json* r = member(entry, kTurn); r && r->is_array() && r->size() == 4) {
    std::array<float, 4> q{};
    for(size_t i = 0; i < q.size(); ++i)
      q[i] = numberOf(&(*r)[i]).value_or(i == 3 ? 1.0f : 0.0f);
    const glm::quat turn(q[3], q[0], q[1], q[2]);
    if(glm::length(turn) > 0.0f)
      key.placement.setRotation(glm::normalize(turn));
  }
  if(const auto angles = vec3Of(member(entry, kAngles))) {
    scene::Transform typed;
    typed.setEuler(*angles);
    if(std::abs(glm::dot(typed.rotation, key.placement.rotation)) > 1.0f - 1e-6f)
      key.placement.eulerDeg = *angles;  // as typed, the same turn
  }
  return key;
}

Json placementKeyJson(const SceneAnimation::PlacementKey& key) {
  Json out           = Json::object();
  out[kTime]         = rounded(key.time, kValuePlaces);
  out[kMove]         = vec3Json(key.placement.translation);
  const glm::quat& r = key.placement.rotation;
  out[kTurn]         = Json::array(
      {rounded(r.x, kValuePlaces), rounded(r.y, kValuePlaces), rounded(r.z, kValuePlaces), rounded(r.w, kValuePlaces)});
  out[kAngles] = vec3Json(key.placement.eulerDeg);
  out[kScale]  = vec3Json(key.placement.scale);
  return out;
}

// A bone channel's name as a scene file's pose writes it ("l_forearm/rotation/z"), the old app's
// animationKey; and back
std::string channelKey(const SceneProp::PoseValue& value) {
  return std::format("{}/{}/{}", value.bone, kPoseKindNames[size_t(value.kind)], kPoseAxisNames[size_t(value.axis)]);
}
std::optional<SceneProp::PoseValue> channelOfKey(std::string_view key) {
  const size_t axisAt = key.rfind('/');
  const size_t kindAt = axisAt == std::string_view::npos || axisAt == 0 ? std::string_view::npos : key.rfind('/', axisAt - 1);
  if(kindAt == std::string_view::npos || kindAt == 0)
    return std::nullopt;
  const std::optional<int> kind = poseKindOf(key.substr(kindAt + 1, axisAt - kindAt - 1));
  const std::optional<int> axis = poseAxisOf(key.substr(axisAt + 1));
  if(!kind || !axis || (*axis == SceneProp::kGeneralScaleAxis && *kind != int(SceneProp::PoseValue::Kind::Scale)))
    return std::nullopt;
  return SceneProp::PoseValue{.bone = std::string(key.substr(0, kindAt)), .kind = SceneProp::PoseValue::Kind(*kind), .axis = *axis};
}

// A pose curve ({bone, kind, axis, keys: [[time, value], [time, value, "constant"]]}); none for one of no
// channel this app reads, or with no key
std::optional<SceneAnimation::PoseCurve> poseCurveOf(const Json& entry) {
  const std::string bone = stringOf(member(entry, kBone));
  const auto        kind = poseKindOf(stringOf(member(entry, kKind)));
  const auto        axis = poseAxisOf(stringOf(member(entry, kAxis)));
  const Json*       keys = member(entry, kKeys);
  if(bone.empty() || !kind || !axis || !keys || !keys->is_array()
     || (*axis == SceneProp::kGeneralScaleAxis && *kind != int(SceneProp::PoseValue::Kind::Scale)))
    return std::nullopt;
  SceneAnimation::PoseCurve curve{.channel = {.bone = bone, .kind = SceneProp::PoseValue::Kind(*kind), .axis = *axis}};
  for(const Json& key : *keys) {
    if(!key.is_array() || key.size() < 2)
      continue;
    const auto time = numberOf(&key[0]), value = numberOf(&key[1]);
    if(time && value && *time >= 0.0f)
      curve.keys.push_back({.time = *time, .value = *value, .held = key.size() > 2 && stringOf(&key[2]) == kHeld});
  }
  std::ranges::stable_sort(curve.keys, {}, &scene::CurveKey::time);
  if(curve.keys.empty())
    return std::nullopt;
  return curve;
}

Json poseCurveJson(const SceneAnimation::PoseCurve& curve) {
  Json out   = Json::object();
  out[kBone] = curve.channel.bone;
  out[kKind] = kPoseKindNames[size_t(curve.channel.kind)];
  out[kAxis] = kPoseAxisNames[size_t(curve.channel.axis)];
  Json keys  = Json::array();
  for(const scene::CurveKey& key : curve.keys) {
    Json entry = Json::array({rounded(key.time, kValuePlaces), rounded(key.value, kValuePlaces)});
    if(key.held)
      entry.push_back(kHeld);
    keys.push_back(std::move(entry));
  }
  out[kKeys] = std::move(keys);
  return out;
}

// The old app's DAZ animation on a figure: one that doesn't say which file it is is dropped; what it
// found keeps only numbers
std::optional<SceneAnimation::Figure> figureAnimationOf(const Json* record) {
  if(!record || !record->is_object())
    return std::nullopt;
  SceneAnimation::Figure out{.asset = stringOf(member(*record, kRel)), .path = stringOf(member(*record, kPath))};
  if(out.asset.empty() && out.path.empty())
    return std::nullopt;
  if(const auto time = numberOf(member(*record, kTime)); time && *time >= 0.0f)
    out.time = *time;
  out.playing = boolOf(member(*record, kPlaying)).value_or(false);
  if(const Json* before = member(*record, kBefore)) {
    if(const Json* bones = member(*before, kBones); bones && bones->is_object())
      for(const auto& [key, value] : bones->items())
        if(auto channel = channelOfKey(key); channel && numberOf(&value)) {
          channel->value = *numberOf(&value);
          out.bonesBefore.push_back(std::move(*channel));
        }
    if(const Json* dials = member(*before, kDials); dials && dials->is_object())
      for(const auto& [name, value] : dials->items())
        if(const auto number = numberOf(&value))
          out.dialsBefore.emplace_back(name, *number);
  }
  return out;
}

void writeFigureAnimation(const SceneAnimation::Figure& figure, Json& out) {
  // its file as the old app said it: by its library path, else by its path, the other not there
  if(!figure.asset.empty()) {
    out[kRel] = figure.asset;
    out.erase(kPath);
  } else {
    out[kPath] = figure.path;
    out.erase(kRel);
  }
  out[kTime]    = rounded(figure.time, kTimePlaces);
  out[kPlaying] = figure.playing;
  Json bones = Json::object(), dials = Json::object();
  for(const SceneProp::PoseValue& value : figure.bonesBefore)
    bones[channelKey(value)] = rounded(value.value, kValuePlaces);
  for(const auto& [name, value] : figure.dialsBefore)
    dials[name] = rounded(value, kValuePlaces);
  Json& before   = objectIn(out, kBefore);
  before[kBones] = std::move(bones);
  before[kDials] = std::move(dials);
}
}  // namespace

void read(const Json& record, SceneProp& prop, std::vector<std::string>& notes) {
  SceneAnimation out;
  if(const Json* figure = member(record, kFigure); figure && prop.kind == SceneProp::Kind::Daz) {
    const Json* animation = member(*figure, kAnimation);
    out.figure            = figureAnimationOf(animation);
    if(animation && !out.figure)
      notes.push_back(std::format("{}'s animation names no file: it is left out", prop.name));
  }
  if(const Json* model = member(record, kModel); model && prop.kind == SceneProp::Kind::Model)
    if(const Json* clip = member(*model, kClip); clip && clip->is_number_integer())
      out.clip = std::max<int32_t>(clip->get<int32_t>(), -1);
  if(const Json* keys = member(record, kKeys); keys && keys->is_object()) {
    if(const Json* placement = member(*keys, kPlacement); placement && placement->is_array())
      for(const Json& entry : *placement)
        if(auto key = placementKeyOf(entry))
          out.placementKeys.push_back(std::move(*key));
    std::ranges::stable_sort(out.placementKeys, {}, &SceneAnimation::PlacementKey::time);
    if(const Json* pose = member(*keys, kPose); pose && pose->is_array())
      for(const Json& entry : *pose)
        if(auto curve = poseCurveOf(entry))
          out.poseKeys.push_back(std::move(*curve));
  }
  if(!out.empty())
    prop.animation = std::make_shared<const SceneAnimation>(std::move(out));
}

void write(const SceneProp& prop, Json& record) {
  const SceneAnimation* animation = prop.animation.get();
  if(prop.kind == SceneProp::Kind::Daz) {
    if(animation && animation->figure)
      writeFigureAnimation(*animation->figure, objectIn(objectIn(record, kFigure), kAnimation));
    else if(Json* figure = record.contains(kFigure) ? &record[kFigure] : nullptr; figure && figure->is_object())
      figure->erase(kAnimation);
  }
  if(prop.kind == SceneProp::Kind::Model) {
    if(animation && animation->clip)
      objectIn(record, kModel)[kClip] = *animation->clip;
    else if(Json* model = record.contains(kModel) ? &record[kModel] : nullptr; model && model->is_object())
      model->erase(kClip);
  }
  if(!animation || (animation->placementKeys.empty() && animation->poseKeys.empty())) {
    record.erase(kKeys);
    return;
  }
  Json& keys      = objectIn(record, kKeys);
  Json  placement = Json::array(), pose = Json::array();
  for(const SceneAnimation::PlacementKey& key : animation->placementKeys)
    placement.push_back(placementKeyJson(key));
  for(const SceneAnimation::PoseCurve& curve : animation->poseKeys)
    pose.push_back(poseCurveJson(curve));
  keys[kPlacement] = std::move(placement);
  keys[kPose]      = std::move(pose);
}

void readPlayback(const Json& file, SceneFile& out) {
  const Json* timeline = member(file, kAnimation);
  if(!timeline || !timeline->is_object())
    return;
  ScenePlayback playback;
  if(const auto time = numberOf(member(*timeline, kTime)); time && *time >= 0.0f)
    playback.time = *time;
  playback.playing = boolOf(member(*timeline, kPlaying)).value_or(false);
  playback.loop    = boolOf(member(*timeline, kLoop)).value_or(true);
  if(const auto speed = numberOf(member(*timeline, kSpeed)))
    playback.speed = std::clamp(*speed, kSlowest, kFastest);
  if(const auto fps = numberOf(member(*timeline, kFps)))
    playback.fps = std::clamp(*fps, kFewestFps, kMostFps);
  if(const auto length = numberOf(member(*timeline, kLength)))
    playback.length = std::clamp(*length, kShortestLength, kLongestLength);
  out.playback = std::make_shared<const ScenePlayback>(playback);
}

void writePlayback(const ScenePlayback* playback, Json& file) {
  if(!playback)
    return;
  Json& out     = objectIn(file, kAnimation);
  out[kTime]    = rounded(playback->time, kTimePlaces);
  out[kPlaying] = playback->playing;
  out[kSpeed]   = rounded(playback->speed, kValuePlaces);
  out[kLoop]    = playback->loop;
  out[kFps]     = rounded(playback->fps, kValuePlaces);
  out[kLength]  = rounded(playback->length, kValuePlaces);
}

}  // namespace fv::io::animation
