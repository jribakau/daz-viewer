// The session's timeline: playback of what moves in the document (a model's clip, a DAZ animation on a
// figure, the user's keys), the clips and keys edited, and what a scene file keeps of them
#include "engine/session/session_animation.hpp"

#include "engine/core/cancel.hpp"
#include "engine/daz/editable.hpp"
#include "engine/daz/gait.hpp"
#include "engine/daz/pose.hpp"
#include "engine/daz/pose_clip.hpp"
#include "engine/io/scene_animation.hpp"
#include "engine/io/scene_file.hpp"
#include "engine/session/session.hpp"
#include "engine/session/session_wardrobe.hpp"

#include <nvutils/logger.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <set>

namespace fv::session {

namespace {
using Clock = std::chrono::steady_clock;

// How often what shows the document reads it while the timeline plays: ten times a second, as the old app
// sent the Pose tab its sliders while a clip played; paused, at every change
constexpr auto kPlayingRefresh = std::chrono::milliseconds(100);
// The longest step a frame takes, seconds: a frame that took longer to draw (a figure's reshape) moves the
// timeline on by this, not by all it took, so a slow figure plays slower rather than skipping its motion
// (the old app's quarter of a second)
constexpr float kLongestStep = 0.25f;
// How near its end a timeline stands to be at its end, seconds: what Play from there starts over from
constexpr float kAtEnd = 1e-3f;
// The keys a second of a gait's loop put on a figure (daz/gait.hpp): a frame of a 30 fps timeline each,
// so a step's contacts land on keys; the curves are smooth enough that its keys between are straight
constexpr float kGaitClipFps = 30.0f;

// Whether `prop` is a DAZ figure whose model is behind its dials (session.cpp's `behind`)
bool stillShaping(const doc::Prop& prop) {
  return prop.figure && prop.shaping && prop.model && (!prop.shape || !(prop.shape->values == *prop.shaping));
}

// `name`'s value set on `values`: a dial back where the figure's file stands it is no longer the user's
// (Session::setDials'); one the figure hasn't stays as it is
void setDial(daz::ShapeValues& values, const daz::EditableFigure& figure, const std::string& name, float value) {
  const auto loaded = figure.loadedValue(name);
  if(!loaded)
    return;
  if(value == *loaded)
    values.dials.erase(name);
  else
    values.dials[name] = value;
}

daz::PoseValue poseValueOf(const doc::BoneValue& value) {
  return {.bone   = value.channel.bone,
          .motion = daz::Motion(value.channel.motion),
          .axis   = value.channel.axis,
          .value  = value.value};
}

// `values` with a DAZ animation's channels back where they stood before it came
void putBack(daz::ShapeValues& values, const daz::EditableFigure& figure, const doc::FigureAnimation& animation) {
  std::vector<daz::PoseValue> before;
  for(const doc::BoneValue& value : animation.bonesBefore)
    before.push_back(poseValueOf(value));
  daz::applyPose(values, figure.poseRig(), before);
  for(const auto& [name, value] : animation.dialsBefore)
    setDial(values, figure, name, value);
}

// `values` with `clip`'s channels as it stands them `time` seconds in (held at its ends)
void putClipAt(daz::ShapeValues& values, const daz::EditableFigure& figure, const daz::FigureClip& clip, float time) {
  const float at = std::clamp(time, 0.0f, clip.duration);
  daz::applyPose(values, figure.poseRig(), clip.poseAt(at));
  for(const auto& [name, value] : clip.dialsAt(at))
    setDial(values, figure, name, value);
}

// Where each channel `clip` moves stands in `values`, onto `animation`'s before lists where they haven't
// it yet: what a DAZ animation put on finds, which Rest pose and taking it off put back
void recordBefore(doc::FigureAnimation& animation, const daz::ShapeValues& values, const daz::EditableFigure& figure, const daz::FigureClip& clip) {
  const daz::PoseRig&        rig = figure.poseRig();
  const daz::PoseReading     reading(values, rig);
  std::set<doc::BoneChannel> listed;
  for(const doc::BoneValue& value : animation.bonesBefore)
    listed.insert(value.channel);
  for(const daz::BoneCurve& c : clip.bones)
    if(const daz::PoseBone* bone = rig.find(c.bone))
      if(const daz::PoseAxis* axis = bone->find(c.motion, c.axis)) {
        const doc::BoneChannel channel{.bone = bone->id, .motion = uint8_t(c.motion), .axis = uint8_t(c.axis)};
        if(listed.insert(channel).second)
          animation.bonesBefore.push_back(
              {.channel = channel, .value = reading.value(uint32_t(bone - rig.bones.data()), size_t(axis - bone->axes.data()))});
      }
  for(const auto& [dial, curve] : clip.dials)
    if(!std::ranges::contains(animation.dialsBefore, dial, &std::pair<std::string, float>::first)) {
      const auto set = values.dials.find(dial);
      animation.dialsBefore.emplace_back(dial, set != values.dials.end() ? set->second : figure.loadedValue(dial).value_or(0.0f));
    }
}

// `animation` with its DAZ animation `figure` in place of the one it has
std::shared_ptr<const doc::Animation> withFigure(const doc::Animation& animation, std::shared_ptr<const doc::FigureAnimation> figure) {
  doc::Animation with = animation;
  with.figure         = std::move(figure);
  return std::make_shared<const doc::Animation>(std::move(with));
}

// `animation`'s DAZ animation standing at `time` on it; itself when it stands there already
std::shared_ptr<const doc::Animation> figureTimed(const std::shared_ptr<const doc::Animation>& animation, float time) {
  if(!animation || !animation->figure || animation->figure->time == time)
    return animation;
  auto figure  = std::make_shared<doc::FigureAnimation>(*animation->figure);
  figure->time = time;
  return withFigure(*animation, std::move(figure));
}

// An edit landing of itself that can't go beneath a drag begun since: a step of its own after it
std::shared_ptr<const doc::Scene> ownStep(const std::shared_ptr<const doc::Scene>&) {
  return nullptr;
}

// The name of a scene file's library path's file, without its folders and its extension
std::string stemOf(std::string_view file) {
  const std::string_view base = file.substr(file.find_last_of("/\\") + 1);
  return std::string(base.substr(0, base.rfind('.')));
}

// What a DAZ animation of library path `asset` is called: a gait's name ("Light run"), else its file's
std::string animationName(std::string_view asset) {
  if(const std::optional<daz::Gait> gait = daz::gaitOfAsset(asset))
    return std::string(daz::gaitLabel(*gait));
  return stemOf(asset);
}

// `figure`'s loop of `gait`, its joints where `shape` stands them (none: at rest); none for a figure
// without a hip, legs and feet
std::shared_ptr<const daz::FigureClip> gaitClipOf(const daz::EditableFigure& figure, const daz::Shape* shape, daz::Gait gait) {
  std::span<const daz::PosedBone> shaped;
  if(shape)
    shaped = shape->bones;
  const std::optional<daz::GaitRig> rig = daz::GaitRig::of(figure.rig(), figure.poseRig(), shaped);
  return rig ? std::make_shared<const daz::FigureClip>(rig->clip(gait, kGaitClipFps)) : nullptr;
}
}  // namespace

namespace detail {

std::shared_ptr<const doc::Scene> animatedAt(const doc::Scene& scene, float time, bool figures) {
  std::shared_ptr<doc::Scene> out;
  for(size_t i = 0; i < scene.props.size(); ++i) {
    const doc::Prop& prop = scene.props[i];
    if(!doc::animated(prop))
      continue;
    doc::Prop             next      = prop;
    const doc::Animation* animation = prop.animation.get();
    if(const scene::Clip* clip = doc::playingClip(prop))
      next.pose = scene::clipPose(*prop.model, *clip, time);
    if(animation && !animation->keys.placement.empty())
      next.placement = doc::placementAt(animation->keys.placement, time);
    const doc::FigureAnimation* moving = figures ? doc::movingFigure(prop) : nullptr;
    if(prop.figure && prop.shaping && (moving || (animation && !animation->keys.pose.empty()))) {
      auto values = std::make_shared<daz::ShapeValues>(*prop.shaping);
      if(moving) {
        putClipAt(*values, *prop.figure, *moving->clip, time);
        next.animation = figureTimed(prop.animation, std::clamp(time, 0.0f, moving->duration));
      }
      // the user's keys over its DAZ animation's
      std::vector<daz::PoseValue> keyed;
      for(const auto& [channel, curve] : animation->keys.pose)
        keyed.push_back(
            {.bone = channel.bone, .motion = daz::Motion(channel.motion), .axis = channel.axis, .value = curve.at(time)});
      daz::applyPose(*values, prop.figure->poseRig(), keyed);
      if(!(*values == *prop.shaping))
        next.shaping = std::move(values);
    }
    if(next.pose == prop.pose && next.placement == prop.placement && next.shaping == prop.shaping && next.animation == prop.animation)
      continue;
    if(!out)
      out = std::make_shared<doc::Scene>(scene);
    out->props[i] = std::move(next);
  }
  return out;
}

std::shared_ptr<const doc::Animation> animationOf(const io::SceneProp& prop) {
  if(!prop.animation || prop.animation->empty())
    return nullptr;
  const io::SceneAnimation& read = *prop.animation;
  doc::Animation            out{.clip = read.clip.value_or(0)};
  if(read.figure) {
    // as the file has it, read from its file once its figure is (Session::readAnimations); a VaM clip never
    const io::SceneAnimation::Figure& saved = *read.figure;
    const std::string                 name =
        saved.vam && !saved.vamClip.empty() ? saved.vamClip : animationName(saved.asset.empty() ? saved.path : saved.asset);
    auto figure = std::make_shared<doc::FigureAnimation>(
        doc::FigureAnimation{.name = name, .asset = saved.asset, .time = saved.time, .vam = saved.vam});
    if(saved.asset.empty())
      figure->file = std::filesystem::path(std::u8string(saved.path.begin(), saved.path.end()));
    for(const io::SceneProp::PoseValue& value : saved.bonesBefore)
      figure->bonesBefore.push_back(
          {.channel = {.bone = value.bone, .motion = uint8_t(value.kind), .axis = uint8_t(value.axis)}, .value = value.value});
    figure->dialsBefore = saved.dialsBefore;
    out.figure          = std::move(figure);
  }
  for(const io::SceneAnimation::PlacementKey& key : read.placementKeys)
    out.keys.placement.push_back({.time = key.time, .placement = key.placement});
  for(const io::SceneAnimation::PoseCurve& curve : read.poseKeys) {
    const doc::BoneChannel channel{
        .bone = curve.channel.bone, .motion = uint8_t(curve.channel.kind), .axis = uint8_t(curve.channel.axis)};
    const auto at = std::ranges::lower_bound(out.keys.pose, channel, {}, &std::pair<doc::BoneChannel, scene::Curve>::first);
    if(at == out.keys.pose.end() || at->first != channel)
      out.keys.pose.insert(at, {channel, scene::Curve{.keys = curve.keys}});
  }
  if(out == doc::Animation{})
    return nullptr;
  return std::make_shared<const doc::Animation>(std::move(out));
}

std::shared_ptr<const io::SceneAnimation> sceneAnimationOf(const doc::Prop& prop, bool playing) {
  if(!prop.animation)
    return nullptr;
  const doc::Animation& animation = *prop.animation;
  io::SceneAnimation    out;
  if(const doc::FigureAnimation* figure = animation.figure.get()) {
    // where it stands on it, its own time (one not read, or not found, as the file had it)
    const std::u8string path = figure->file.generic_u8string();
    io::SceneAnimation::Figure saved{.asset = figure->asset,
                                     .path  = std::string(path.begin(), path.end()),
                                     .time = figure->clip ? std::clamp(figure->time, 0.0f, figure->duration) : figure->time,
                                     .playing = playing && figure->clip,
                                     .vam     = figure->vam};
    for(const doc::BoneValue& value : figure->bonesBefore)
      saved.bonesBefore.push_back({.bone  = value.channel.bone,
                                   .kind  = io::SceneProp::PoseValue::Kind(value.channel.motion),
                                   .axis  = value.channel.axis,
                                   .value = value.value});
    saved.dialsBefore = figure->dialsBefore;
    out.figure        = std::move(saved);
  }
  // a hidden model's, or one its file couldn't give, too: as the file had it
  if(animation.clip != 0)
    out.clip = animation.clip;
  for(const doc::PlacementKey& key : animation.keys.placement)
    out.placementKeys.push_back({.time = key.time, .placement = key.placement});
  for(const auto& [channel, curve] : animation.keys.pose)
    out.poseKeys.push_back(
        {.channel = {.bone = channel.bone, .kind = io::SceneProp::PoseValue::Kind(channel.motion), .axis = channel.axis},
         .keys = curve.keys});
  if(out.empty())
    return nullptr;
  return std::make_shared<const io::SceneAnimation>(std::move(out));
}

std::shared_ptr<const daz::FigureClip> presetClip(daz::AssetStore& store, const std::string& file, const daz::EditableFigure& figure) {
  const auto read = daz::readPoseFile(store, file);
  if(!read)
    return nullptr;
  daz::FigureClip clip = daz::clipOnFigure(store, *read, file, figure);
  if((clip.bones.empty() && clip.dials.empty()) || (!clip.animated && clip.madeFor.empty()))
    return nullptr;
  return std::make_shared<const daz::FigureClip>(std::move(clip));
}

}  // namespace detail

float Session::timelineEnd() const {
  const doc::Scene& scene = *m_doc.scene;
  const float       end   = doc::timelineEnd(scene);
  // keys, or nothing that plays of itself: room to key past the last key
  const bool keyed = std::ranges::any_of(scene.props, [](const doc::Prop& prop) {
    return prop.animation && !prop.animation->keys.empty();
  });
  const bool plays = std::ranges::any_of(scene.props, [](const doc::Prop& prop) {
    return doc::playingClip(prop) || doc::movingFigure(prop);
  });
  return keyed || !plays ? std::max(end, m_playback.length) : end;
}

bool Session::animated() const {
  return std::ranges::any_of(m_doc.scene->props, [](const doc::Prop& prop) { return doc::animated(prop); });
}

void Session::animationChanged() {
  if(m_animationListener)
    m_animationListener();
}

void Session::documentShown() {
  const auto now = Clock::now();
  if(moving() && now - m_toldPlaying < kPlayingRefresh) {
    // what is drawn of it keeps up with each frame: the view through a camera that moves, the markers
    // of the cameras and lights that do; the panels read it ten times a second
    followViewCamera();
    updateMarkers();
    return;
  }
  m_toldPlaying = now;
  documentChanged();
}

bool Session::patchEvery(const doc::History::Rebase& change) {
  std::map<const doc::Scene*, std::shared_ptr<const doc::Scene>> patched;
  const auto once = [&](const std::shared_ptr<const doc::Scene>& version) -> std::shared_ptr<const doc::Scene> {
    if(!version)
      return version;
    const auto [at, added] = patched.try_emplace(version.get(), version);
    if(added)
      if(std::shared_ptr<const doc::Scene> made = change(version))
        at->second = std::move(made);
    return at->second;
  };
  const std::shared_ptr<const doc::Scene> current = once(m_doc.scene);
  m_saved                                         = once(m_saved);
  m_savedShown                                    = once(m_savedShown);
  m_history.patch(once);
  if(current == m_doc.scene)
    return false;
  m_doc.scene    = current;
  m_versionSince = Clock::now();
  return true;
}

void Session::showAnimation(bool moved) {
  if(!m_playback.shown)
    return;
  std::shared_ptr<const doc::Scene> shown = detail::animatedAt(*m_doc.scene, m_playback.time, moved);
  if(!shown)
    return;
  // no undo step, and no change to save: a version saved shows its timeline wherever it stands (m_saved
  // stays what the file holds, which a save writes what changed against)
  if(m_doc.scene == m_saved || m_doc.scene == m_savedShown)
    m_savedShown = shown;
  m_doc.scene    = std::move(shown);
  m_versionSince = Clock::now();
  drawScene();
  documentShown();
}

void Session::tickAnimation() {
  if(!m_playback.playing)
    return;
  // a figure of the frame before is being reshaped: the next frame goes once it is, so a figure plays at
  // the rate it can be shaped; the scene's build meanwhile coalesces into the newest frame (drawScene)
  if(!m_reshaping.empty())
    return;
  const auto  now  = Clock::now();
  const float step = std::min(std::chrono::duration<float>(now - m_playedAt).count(), kLongestStep) * m_playback.speed;
  m_playedAt       = now;
  const float end  = timelineEnd();
  if(end <= 0.0f || !animated())
    return;  // nothing that moves yet (a DAZ animation still being read)
  float time = m_playback.time + step;
  if(time >= end) {
    if(m_playback.loop)
      time = std::fmod(time, end);
    else {
      time               = end;
      m_playback.playing = false;
    }
  }
  m_playback.time  = time;
  m_playback.shown = true;
  showAnimation(true);
  if(!m_playback.playing) {
    updateSkinRain();   // the rain on the skin runs for the frame it stopped at
    documentChanged();  // stopped at its end: what shows the document reads where
  }
  animationChanged();
}

void Session::play() {
  stopWalking();  // the timeline moves the figures, not the keys
  const float end = timelineEnd();
  if(end <= 0.0f || !animated())
    return;
  if(m_playback.time >= end - kAtEnd && !m_playback.loop)
    m_playback.time = 0.0f;
  m_playback.playing = true;
  m_playback.shown   = true;
  m_playedAt         = Clock::now();
  showAnimation(true);
  animationChanged();
}

void Session::pause() {
  if(!m_playback.playing)
    return;
  m_playback.playing = false;
  updateSkinRain();   // the rain on the skin runs for the frame it stopped at, drawn or not
  documentChanged();  // where it stopped, read in full
  animationChanged();
}

void Session::seek(float time) {
  m_playback.playing = false;
  m_playback.time    = std::clamp(time, 0.0f, timelineEnd());
  m_playback.shown   = true;
  showAnimation(true);
  animationChanged();
}

void Session::stepFrames(int frames) {
  const float frame = std::round(m_playback.time * m_playback.fps) + float(frames);
  seek(frame / m_playback.fps);
}

void Session::restPose() {
  m_playback.playing = false;
  m_playback.time    = 0.0f;
  m_playback.shown   = false;
  // what moves back at rest, as no undo step (the old app's Stop): a figure's DAZ animation at its start
  std::shared_ptr<doc::Scene> rest;
  for(size_t i = 0; i < m_doc.scene->props.size(); ++i) {
    const doc::Prop& prop = m_doc.scene->props[i];
    doc::Prop        next = prop;
    if(doc::playingClip(prop))
      next.pose.clear();  // the model's own
    if(prop.animation && prop.animation->figure && prop.figure && prop.shaping) {
      auto values = std::make_shared<daz::ShapeValues>(*prop.shaping);
      putBack(*values, *prop.figure, *prop.animation->figure);
      if(!(*values == *prop.shaping))
        next.shaping = std::move(values);
      if(doc::movingFigure(prop))
        next.animation = figureTimed(prop.animation, 0.0f);  // one not read yet stays the one its read lands on
    }
    if(next.pose == prop.pose && next.shaping == prop.shaping && next.animation == prop.animation)
      continue;
    if(!rest)
      rest = std::make_shared<doc::Scene>(*m_doc.scene);
    rest->props[i] = std::move(next);
  }
  if(rest) {
    if(m_doc.scene == m_saved || m_doc.scene == m_savedShown)
      m_savedShown = rest;
    m_doc.scene    = std::move(rest);
    m_versionSince = Clock::now();
    drawScene();
    documentChanged();
  }
  animationChanged();
}

void Session::setPlaybackOptions(float speed, bool loop, float fps) {
  m_playback.speed = std::clamp(speed, scene::kSlowestPlayback, scene::kFastestPlayback);
  m_playback.loop  = loop;
  m_playback.fps   = std::clamp(fps, scene::kFewestFps, scene::kMostFps);
  animationChanged();
}

void Session::setTimelineLength(float seconds) {
  m_playback.length = std::clamp(seconds, scene::kShortestTimeline, scene::kLongestTimeline);
  m_playback.time   = std::min(m_playback.time, timelineEnd());
  animationChanged();
}

bool Session::frameDrawn() const {
  if(m_drawing || !m_reshaping.empty() || m_sent != m_doc.scene)
    return false;
  const doc::Scene& scene = *m_doc.scene;
  return std::ranges::none_of(scene.props,
                              [&](const doc::Prop& prop) { return stillShaping(prop) && doc::drawn(scene, prop); });
}

std::shared_ptr<const doc::Scene> Session::autoKeyed(const doc::Scene& before, std::shared_ptr<const doc::Scene> after) const {
  if(!m_autoKey || !m_playback.shown || m_playback.playing || !after)
    return after;
  std::shared_ptr<doc::Scene> keyed;
  for(size_t i = 0; i < after->props.size(); ++i) {
    const doc::Prop& now = after->props[i];
    if(!now.animation || now.animation->keys.empty())
      continue;
    // an edit of its animation itself (a key set, a DAZ animation put on) isn't keyed again
    const doc::Prop* was = before.find(now.id);
    if(!was || was->animation != now.animation)
      continue;
    std::optional<scene::Transform> placement;
    if(!(was->placement == now.placement))
      placement = now.placement;
    std::vector<doc::BoneValue> pose;
    if(now.figure && now.shaping && was->shaping && was->figure == now.figure && !(was->shaping->pose == now.shaping->pose)) {
      const daz::PoseRig&    rig = now.figure->poseRig();
      const daz::PoseReading from(*was->shaping, rig), to(*now.shaping, rig);
      for(uint32_t b = 0; b < rig.bones.size(); ++b)
        for(size_t a = 0; a < rig.bones[b].axes.size(); ++a)
          if(from.value(b, a) != to.value(b, a)) {
            const daz::PoseAxis& axis = rig.bones[b].axes[a];
            pose.push_back({.channel = {.bone = rig.bones[b].id, .motion = uint8_t(axis.motion), .axis = uint8_t(axis.axis)},
                            .value = to.value(b, a)});
          }
    }
    if(!placement && pose.empty())
      continue;
    auto animation  = std::make_shared<doc::Animation>(*now.animation);
    animation->keys = doc::keyedAt(std::move(animation->keys), m_playback.time, placement, pose);
    if(!keyed)
      keyed = std::make_shared<doc::Scene>(*after);
    keyed->props[i].animation = std::move(animation);
  }
  return keyed ? keyed : after;
}

void Session::changeKeys(uint32_t id, doc::Keys keys, std::string label) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop)
    return;
  doc::Animation animation = prop->animation ? *prop->animation : doc::Animation{};
  if(animation.keys == keys)
    return;
  animation.keys = std::move(keys);
  doc::Prop next = *prop;
  next.animation = std::make_shared<const doc::Animation>(std::move(animation));
  edit(doc::withProp(*m_doc.scene, next), std::move(label));
  m_playback.shown = true;
  showAnimation();
  animationChanged();
}

void Session::setKey(uint32_t id) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop)
    return;
  const doc::Animation*       animation = prop->animation.get();
  doc::Keys                   keys      = animation ? animation->keys : doc::Keys{};
  std::vector<doc::BoneValue> pose;
  if(prop->figure && prop->shaping) {
    // the bones the user posed, not those its DAZ animation moves, and those keyed before
    std::set<doc::BoneChannel> moved, keyed;
    if(const doc::FigureAnimation* figure = doc::movingFigure(*prop))
      for(const daz::BoneCurve& c : figure->clip->bones)
        moved.insert({.bone = c.bone, .motion = uint8_t(c.motion), .axis = uint8_t(c.axis)});
    for(const auto& [channel, curve] : keys.pose)
      keyed.insert(channel);
    const daz::PoseRig&    rig = prop->figure->poseRig();
    const daz::PoseReading reading(*prop->shaping, rig);
    for(uint32_t b = 0; b < rig.bones.size(); ++b)
      for(size_t a = 0; a < rig.bones[b].axes.size(); ++a) {
        const daz::PoseAxis& axis = rig.bones[b].axes[a];
        const doc::BoneChannel channel{.bone = rig.bones[b].id, .motion = uint8_t(axis.motion), .axis = uint8_t(axis.axis)};
        const float value = reading.value(b, a);
        if(keyed.contains(channel) || (value != axis.initial && !moved.contains(channel)))
          pose.push_back({.channel = channel, .value = value});
      }
  }
  keys = doc::keyedAt(std::move(keys), m_playback.time, prop->placement, pose);
  changeKeys(id, std::move(keys), std::format("Key {}", prop->name));
}

void Session::deleteKey(uint32_t id, float time) {
  if(const doc::Prop* prop = m_doc.scene->find(id); prop && prop->animation)
    changeKeys(id, doc::withoutKeysAt(prop->animation->keys, time), std::format("Delete a key of {}", prop->name));
}

void Session::moveKey(uint32_t id, float from, float to) {
  if(const doc::Prop* prop = m_doc.scene->find(id); prop && prop->animation)
    changeKeys(id, doc::movedKeys(prop->animation->keys, from, std::max(to, 0.0f)), std::format("Move a key of {}", prop->name));
}

void Session::clearKeys(uint32_t id) {
  if(const doc::Prop* prop = m_doc.scene->find(id); prop && prop->animation)
    changeKeys(id, {}, std::format("Delete the keys of {}", prop->name));
}

void Session::setClip(uint32_t id, int32_t clip) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->model || clip >= int32_t(prop->model->clips.size()) || clip < doc::kNoClip)
    return;
  const auto clipOf = [](const doc::Prop& p) { return p.animation ? p.animation->clip : 0; };
  if(clipOf(*prop) == clip)
    return;
  // the old app's anim.select: no undo step, nor a change to save, though a save keeps it. Into every
  // version, so an undo doesn't take it back.
  const bool changed = patchEvery([&](const std::shared_ptr<const doc::Scene>& version) -> std::shared_ptr<const doc::Scene> {
    const doc::Prop* was = version->find(id);
    if(!was || !was->model || clipOf(*was) == clip)
      return nullptr;
    doc::Animation animation = was->animation ? *was->animation : doc::Animation{};
    animation.clip           = clip;
    doc::Prop next           = *was;
    next.animation = animation == doc::Animation{} ? nullptr : std::make_shared<const doc::Animation>(std::move(animation));
    if(!doc::playingClip(next))
      next.pose.clear();  // none plays: the model's own pose
    return doc::withProp(*version, next);
  });
  if(changed) {
    drawScene();
    documentChanged();
  }
  showAnimation();
  animationChanged();
}

void Session::openAnimation(uint32_t id, const std::string& file, const std::filesystem::path& library) {
  const std::string name = stemOf(file);
  const doc::Prop*  prop = m_doc.scene->find(id);
  if(!prop || !prop->figure) {
    m_errors.push_back(std::format("{} is an animation for a DAZ figure. Select one first, then open it.", name));
    return;
  }
  std::shared_ptr<daz::AssetStore> store = m_daz;
  if(!library.empty()) {
    std::vector<std::filesystem::path> folders{library};
    if(m_daz)
      std::ranges::copy(m_daz->library().roots(), std::back_inserter(folders));
    store = std::make_shared<daz::AssetStore>(daz::Library(std::move(folders)));
  }
  if(!store) {
    m_errors.push_back(std::format("{}: there is no DAZ content library to read it from", name));
    return;
  }
  m_info.loadingName = name;
  ++m_importsUnderWay;
  updateLoading();
  postLoad(name, [this, id, file, name, library, store, figure = prop->figure, asked = m_history.mark()](std::stop_token stop) {
    auto read = daz::readPoseFile(*store, file);
    if(read && !read->animated)
      read = std::unexpected(
          std::format("{} is a still pose, not an animation: open it from the Library or the Pose tab's Load", name));
    std::shared_ptr<const daz::FigureClip> clip;
    if(read)
      clip = std::make_shared<const daz::FigureClip>(daz::clipOnFigure(*store, *read, file, *figure));
    core::throwIfStopped(stop);
    toUiUnlessStopped(stop, [this, id, name, file, library, clip, asked, error = read ? std::string() : read.error()] {
      --m_importsUnderWay;
      updateLoading();
      if(!clip) {
        LOGW("Session: %s\n", error.c_str());
        m_errors.push_back(error);
        return;
      }
      putAnimation(id, name, file, library, clip, true, asked);
    });
  });
}

void Session::putGait(uint32_t id, daz::Gait gait) {
  const std::string name(daz::gaitLabel(gait));
  const doc::Prop*  prop = m_doc.scene->find(id);
  if(!prop || !prop->figure || !prop->shaping) {
    m_errors.push_back(std::format("{} is a gait for a DAZ figure. Select one first, then put it on.", name));
    return;
  }
  std::shared_ptr<const daz::FigureClip> clip = gaitClipOf(*prop->figure, prop->shape.get(), gait);
  if(!clip) {
    std::string said = std::format("{} has no hip, legs and feet to walk on.", prop->name);
    m_notices.push_back({.about = Notice::About::Animation, .text = said});
    m_errors.push_back(std::move(said));
    return;
  }
  stopWalking();  // the timeline moves it now
  putAnimation(id, name, daz::gaitAsset(gait), {}, std::move(clip), true, m_history.mark());
}

void Session::putAnimation(uint32_t                                      id,
                           std::string                                   name,
                           std::string                                   file,
                           std::filesystem::path                         library,
                           std::shared_ptr<const daz::FigureClip>        clip,
                           bool                                          play,
                           uint64_t                                      asked,
                           std::span<const std::pair<std::string, bool>> shown) {
  // on the figure the prop has now: one a wear or a take-off gave it since is of the same body, whose
  // bones and dials the clip names as they were (a DAZ animation plays on through a wear so)
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->figure || !prop->shaping) {
    m_errors.push_back(std::format("{}: its figure has left the scene", name));
    return;
  }
  const daz::EditableFigure& figure = *prop->figure;
  if(clip->bones.empty() && clip->dials.empty()) {
    std::string said = std::format("{}: nothing in this animation matches {}.", name, prop->name);
    m_notices.push_back({.about = Notice::About::Animation, .text = said});
    m_errors.push_back(std::move(said));
    return;
  }
  // where it stands on its figure: its start when it plays, its end held (a pose preset's last frame)
  auto animation = std::make_shared<doc::FigureAnimation>(
      doc::FigureAnimation{.name = name, .clip = clip, .duration = clip->duration, .time = play ? 0.0f : clip->duration});
  if(library.empty())
    animation->asset = file;
  else {
    animation->file    = library / std::filesystem::path(std::u8string(file.begin(), file.end()));
    animation->library = library;
  }
  // the one on it before taken off first (the old app's dropAnimation): its channels back where they stood
  // before it came, those the new one doesn't move too; where the new one's channels stand then is what
  // Rest pose and taking it off put back
  auto values = std::make_shared<daz::ShapeValues>(*prop->shaping);
  if(prop->animation && prop->animation->figure)
    putBack(*values, figure, *prop->animation->figure);
  recordBefore(*animation, *values, figure, *clip);
  putClipAt(*values, figure, *clip, animation->time);
  doc::Prop next = *prop;
  next.animation = withFigure(prop->animation ? *prop->animation : doc::Animation{}, std::move(animation));
  if(!(*values == *prop->shaping))
    next.shaping = std::move(values);
  next.hiddenItems = detail::itemsShown(figure, prop->hiddenItems, shown);  // a geograft's Apply or Remove
  // the figure alone: the timeline, and what else it moves, stay where they stand (each figure's DAZ
  // animation has its own time, as the old app's), so the edit keys nothing of another prop
  editLanded(doc::withProp(*m_doc.scene, next), std::format("Put {} on {}", name, prop->name), asked, ownStep);
  if(play) {
    // played from Import: the timeline from its start
    m_playback.time    = 0.0f;
    m_playback.playing = true;
    m_playback.shown   = true;
    m_playedAt         = Clock::now();
    showAnimation(true);
  }
  // said as the old app said it: played from Import; held from the Library as its pose preset was put on
  const doc::Prop*  on    = m_doc.scene->find(id);
  const std::string owner = on ? on->name : std::string();
  const std::string fitted =
      clip->madeFor.empty() ? std::string() : std::format(", fitted from the {} it was made for", clip->madeFor);
  const std::string skipped = clip->skipped == 0 ?
                                  std::string() :
                                  std::format("{} of its controls aren't on this figure and were skipped.", clip->skipped);
  const std::string length = std::format("{:.1f} s", clip->duration);
  std::string       said;
  if(play)
    said = std::format("Playing {} on {} ({}){}. The Animation tab has its controls.{}{}", name, owner, length, fitted,
                       skipped.empty() ? "" : " ", skipped);
  else {
    const std::string held =
        std::format(" at its last frame{}. It's an animation ({}): the Animation tab plays it.", fitted, length);
    said = skipped.empty() ? std::format("Applied {} to {}{}", name, owner, held) :
                             std::format("Applied {}{} {}", name, held, skipped);
  }
  LOGI("Session: %s\n", said.c_str());
  m_notices.push_back({.about = play ? Notice::About::Animation : Notice::About::PosePreset, .text = std::move(said)});
  animationChanged();
}

bool Session::takePresetClip(uint32_t                                         id,
                             const std::string&                               name,
                             const std::string&                               file,
                             const std::filesystem::path&                     library,
                             std::shared_ptr<const daz::FigureClip>           clip,
                             uint64_t                                         asked,
                             const std::vector<std::pair<std::string, bool>>& shown) {
  if(!clip)
    return false;
  // its keys run over time: held as the figure's animation, at its end, which is the pose the file sets
  if(clip->animated) {
    putAnimation(id, name, file, library, std::move(clip), false, asked, shown);
    return true;
  }
  // a still pose made for another Genesis: its last frame, retargeted, and not held; on the figure the
  // prop has now, as putAnimation puts it
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->figure || !prop->shaping)
    return false;
  auto values = std::make_shared<daz::ShapeValues>(*prop->shaping);
  putClipAt(*values, *prop->figure, *clip, clip->duration);
  std::vector<std::string> hidden = detail::itemsShown(*prop->figure, prop->hiddenItems, shown);
  std::string said = std::format("Applied {} to {}, fitted from the {} it was made for", name, prop->name, clip->madeFor);
  if(clip->skipped > 0)
    said += std::format(". {} of its controls aren't on this figure and were skipped.", clip->skipped);
  LOGI("Session: %s\n", said.c_str());
  m_notices.push_back({.about = Notice::About::PosePreset, .text = std::move(said)});
  if(*values == *prop->shaping && hidden == prop->hiddenItems)
    return true;
  doc::Prop next   = *prop;
  next.shaping     = std::move(values);
  next.hiddenItems = std::move(hidden);
  editLanded(doc::withProp(*m_doc.scene, next), std::format("Put {} on {}", name, prop->name), asked, ownStep);
  return true;
}

void Session::removeAnimation(uint32_t id) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->animation || !prop->animation->figure)
    return;
  const doc::FigureAnimation& figure = *prop->animation->figure;
  doc::Prop                   next   = *prop;
  if(prop->figure && prop->shaping) {
    auto values = std::make_shared<daz::ShapeValues>(*prop->shaping);
    putBack(*values, *prop->figure, figure);
    next.shaping = std::move(values);
  }
  doc::Animation rest = *prop->animation;
  rest.figure.reset();
  next.animation = rest == doc::Animation{} ? nullptr : std::make_shared<const doc::Animation>(std::move(rest));
  edit(doc::withProp(*m_doc.scene, next), std::format("Take {} off {}", figure.name, prop->name));
  if(timelineEnd() <= 0.0f)
    m_playback.playing = false;  // nothing left to play
  showAnimation();
  animationChanged();
}

bool Session::readingAnimation(uint32_t id) const {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->animation || !prop->animation->figure)
    return false;
  const auto read = m_animationReads.find(prop->animation->figure);
  return read != m_animationReads.end() && read->second.stop_possible() && !read->second.stop_requested();
}

void Session::takeTimeline(const io::SceneFile* file) {
  // where it stood and whether it played, as the file keeps it: its timeline, else its first figure's
  // DAZ animation (the old app's); how it plays stays as it was where the file doesn't say
  bool                                      figures = false;
  std::optional<io::SceneAnimation::Figure> first;
  if(file)
    for(const io::SceneProp& prop : file->props) {
      if(!prop.animation || !prop.animation->figure)
        continue;
      const io::SceneAnimation::Figure& saved = *prop.animation->figure;
      if(saved.vam) {
        // the old app's VaM Timeline clip: kept as the file has it, said once
        std::string said = std::format("{}'s VaM Timeline clip {} isn't played by this app: the scene file keeps it",
                                       prop.name, saved.vamClip.empty() ? stemOf(saved.path) : saved.vamClip);
        LOGI("Session: %s\n", said.c_str());
        m_notices.push_back({.about = Notice::About::Open, .text = std::move(said)});
        continue;
      }
      figures = true;
      if(!first)
        first = saved;
    }
  m_playback.time    = 0.0f;
  m_playback.playing = m_playOnOpen && animated();
  m_playback.length  = scene::kDefaultTimeline;
  if(file && file->playback) {
    m_playback.time    = file->playback->time;
    m_playback.playing = file->playback->playing;
    m_playback.length  = std::clamp(file->playback->length, scene::kShortestTimeline, scene::kLongestTimeline);
    setPlaybackOptions(file->playback->speed, file->playback->loop, file->playback->fps);
  } else if(first) {
    m_playback.time    = first->time;
    m_playback.playing = first->playing;
  }
  m_playback.shown = figures || animated();
  m_playedAt       = Clock::now();
  // its clips and keys at its time; each figure as the file poses it, at its own DAZ animation's time
  showAnimation();
  animationChanged();
}

void Session::readAnimations() {
  for(const doc::Prop& prop : m_doc.scene->props) {
    const std::shared_ptr<const doc::FigureAnimation> wanted = prop.animation ? prop.animation->figure : nullptr;
    if(!prop.figure || !wanted || wanted->clip || wanted->vam)
      continue;
    // under way, or tried: not asked for again, unless an open of another stopped it and failed
    if(const auto tried = m_animationReads.find(wanted); tried != m_animationReads.end() && !tried->second.stop_requested())
      continue;
    m_animationReads[wanted] = m_loads.get_token();
    ++m_importsUnderWay;
    postLoad(wanted->name, [this, id = prop.id, who = prop.name, figure = prop.figure, shape = prop.shape, wanted,
                            daz = m_daz](std::stop_token stop) {
      // by its library path in the library's folders, else where it is on disk in a content folder of its
      // own (Library::placeOf reads the disk: here, not on the UI thread)
      std::string                      path = wanted->asset;
      std::filesystem::path            library;
      std::shared_ptr<daz::AssetStore> store = daz;
      if(path.empty() && daz)
        if(const auto place = daz->library().placeOf(wanted->file)) {
          path = place->path;
          if(!place->ours) {
            library                                  = place->root;
            std::vector<std::filesystem::path> roots = {library};
            std::ranges::copy(daz->library().roots(), std::back_inserter(roots));
            store = std::make_shared<daz::AssetStore>(daz::Library(std::move(roots)));
          }
        }
      std::string                            problem;
      std::shared_ptr<const daz::FigureClip> clip;
      // what fails is said, and the read is over all the same: it isn't asked for again
      try {
        if(const std::optional<daz::Gait> gait = daz::gaitOfAsset(wanted->asset)) {
          // a gait: no file's, made again from the figure as it was put on
          clip = gaitClipOf(*figure, shape.get(), *gait);
          if(!clip)
            problem = std::format("{}'s {}: it has no hip, legs and feet to walk on", who, wanted->name);
        } else if(!store || path.empty()) {
          const std::u8string where = wanted->file.u8string();
          problem = std::format("{}'s animation {} isn't in a DAZ content library", who,
                                wanted->asset.empty() ? std::string(where.begin(), where.end()) : wanted->asset);
        } else if(const auto read = daz::readPoseFile(*store, path); !read)
          problem = std::format("{}'s animation {}: {}", who, wanted->name, read.error());
        else
          clip = std::make_shared<const daz::FigureClip>(daz::clipOnFigure(*store, *read, path, *figure));
      } catch(const std::bad_alloc&) {
        problem = std::format("{}'s animation {}: there isn't the memory to read it", who, wanted->name);
      } catch(const std::exception& e) {
        problem = std::format("{}'s animation {}: {}", who, wanted->name, e.what());
      }
      core::throwIfStopped(stop);
      toUiUnlessStopped(stop,
                        [this, id, wanted, clip, library, problem] { animationRead(id, wanted, clip, library, problem); });
    });
  }
}

void Session::animationRead(uint32_t                                           id,
                            const std::shared_ptr<const doc::FigureAnimation>& wanted,
                            std::shared_ptr<const daz::FigureClip>             clip,
                            const std::filesystem::path&                       library,
                            const std::string&                                 problem) {
  --m_importsUnderWay;
  m_animationReads[wanted] = {};  // tried: not asked for again
  updateLoading();
  if(!problem.empty()) {
    LOGW("Session: %s\n", problem.c_str());
    m_errors.push_back(problem);  // listed all the same, and a save writes it back as it came
  }
  if(!clip) {
    documentChanged();  // listed as not found
    animationChanged();
    return;
  }
  // as the file has it: its own time, where its channels stood before it came, and the rest of them as
  // the figure stands now (the old app's)
  auto read      = std::make_shared<doc::FigureAnimation>(*wanted);
  read->clip     = clip;
  read->duration = clip->duration;
  read->time     = std::clamp(wanted->time, 0.0f, clip->duration);
  if(!library.empty())
    read->library = library;
  // on the figure the prop has now: a wear or a take-off since it was asked for gives it another of the
  // same body, whose bones and dials the clip names as they were
  if(const doc::Prop* prop = m_doc.scene->find(id); prop && prop->figure && prop->shaping)
    recordBefore(*read, *prop->shaping, *prop->figure, *clip);
  // into every version that has it, the one saved too: what the file opened as, saved as it is
  const std::shared_ptr<const doc::FigureAnimation> made = read;
  const bool changed = patchEvery([&](const std::shared_ptr<const doc::Scene>& version) -> std::shared_ptr<const doc::Scene> {
    const doc::Prop* prop = version->find(id);
    if(!prop || !prop->figure || !prop->animation || prop->animation->figure != wanted)
      return nullptr;
    doc::Prop next = *prop;
    next.animation = withFigure(*prop->animation, made);
    return doc::withProp(*version, next);
  });
  if(changed) {
    drawScene();
    documentChanged();
  }
  animationChanged();
}

}  // namespace fv::session
