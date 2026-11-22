// The session's timeline: playback of what moves in the document (a model's clip, a DAZ animation on a
// figure, the user's keys), the clips and keys edited, and what a scene file keeps of them
#include "engine/session/session_animation.hpp"

#include "engine/core/cancel.hpp"
#include "engine/daz/editable.hpp"
#include "engine/daz/pose.hpp"
#include "engine/daz/pose_clip.hpp"
#include "engine/io/scene_animation.hpp"
#include "engine/io/scene_file.hpp"
#include "engine/session/session.hpp"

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
// The slowest and fastest a timeline plays, and the fewest and most frames a second it steps by
constexpr float kSlowest = 0.01f, kFastest = 100.0f;
constexpr float kFewestFps = 1.0f, kMostFps = 240.0f;
// How near its end a timeline stands to be at its end, seconds: what Play from there starts over from
constexpr float kAtEnd = 1e-3f;
// The shortest and longest a timeline's length may be set, seconds: a frame at the fastest rate, an hour
constexpr float kShortestLength = 1.0f / kMostFps, kLongestLength = 3600.0f;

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

// An edit landing of itself that can't go beneath a drag begun since: a step of its own after it
std::shared_ptr<const doc::Scene> ownStep(const std::shared_ptr<const doc::Scene>&) {
  return nullptr;
}

// The name of a scene file's library path's file, without its folders and its extension
std::string stemOf(std::string_view file) {
  const std::string_view base = file.substr(file.find_last_of('/') + 1);
  return std::string(base.substr(0, base.rfind('.')));
}
}  // namespace

namespace detail {

std::shared_ptr<const doc::Scene> animatedAt(const doc::Scene& scene, float time) {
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
    const bool figureMoves = animation && animation->figure && animation->figure->clip;
    if(prop.figure && prop.shaping && animation && (figureMoves || !animation->keys.pose.empty())) {
      auto                        values = std::make_shared<daz::ShapeValues>(*prop.shaping);
      std::vector<daz::PoseValue> pose;
      if(figureMoves) {
        const daz::FigureClip& clip = *animation->figure->clip;
        const float            at   = std::min(time, clip.duration);
        pose                        = clip.poseAt(at);
        for(const auto& [name, value] : clip.dialsAt(at))
          setDial(*values, *prop.figure, name, value);
      }
      // the user's keys over its DAZ animation's
      for(const auto& [channel, curve] : animation->keys.pose)
        pose.push_back(
            {.bone = channel.bone, .motion = daz::Motion(channel.motion), .axis = channel.axis, .value = curve.at(time)});
      daz::applyPose(*values, prop.figure->poseRig(), pose);
      if(!(*values == *prop.shaping))
        next.shaping = std::move(values);
    }
    if(next.pose == prop.pose && next.placement == prop.placement && next.shaping == prop.shaping)
      continue;
    if(!out)
      out = std::make_shared<doc::Scene>(scene);
    out->props[i] = std::move(next);
  }
  return out;
}

std::shared_ptr<const doc::Animation> animationOf(const io::SceneProp& prop) {
  if(!prop.animation || (!prop.animation->clip && prop.animation->placementKeys.empty() && prop.animation->poseKeys.empty()))
    return nullptr;
  const io::SceneAnimation& read = *prop.animation;
  doc::Animation            out{.clip = read.clip.value_or(0)};
  for(const io::SceneAnimation::PlacementKey& key : read.placementKeys)
    out.keys.placement.push_back({.time = key.time, .placement = key.placement});
  for(const io::SceneAnimation::PoseCurve& curve : read.poseKeys) {
    const doc::BoneChannel channel{
        .bone = curve.channel.bone, .motion = uint8_t(curve.channel.kind), .axis = uint8_t(curve.channel.axis)};
    const auto at = std::ranges::lower_bound(out.keys.pose, channel, {}, &std::pair<doc::BoneChannel, scene::Curve>::first);
    if(at == out.keys.pose.end() || at->first != channel)
      out.keys.pose.insert(at, {channel, scene::Curve{.keys = curve.keys}});
  }
  return std::make_shared<const doc::Animation>(std::move(out));
}

std::shared_ptr<const io::SceneAnimation> sceneAnimationOf(const doc::Prop& prop, float time, bool playing) {
  if(!prop.animation)
    return nullptr;
  const doc::Animation& animation = *prop.animation;
  io::SceneAnimation    out;
  if(const doc::FigureAnimation* figure = animation.figure.get()) {
    const std::u8string        path = figure->file.generic_u8string();
    io::SceneAnimation::Figure saved{.asset   = figure->asset,
                                     .path    = std::string(path.begin(), path.end()),
                                     .time    = std::clamp(time, 0.0f, figure->duration),
                                     .playing = playing};
    for(const doc::BoneValue& value : figure->bonesBefore)
      saved.bonesBefore.push_back({.bone  = value.channel.bone,
                                   .kind  = io::SceneProp::PoseValue::Kind(value.channel.motion),
                                   .axis  = value.channel.axis,
                                   .value = value.value});
    saved.dialsBefore = figure->dialsBefore;
    out.figure        = std::move(saved);
  }
  if(prop.model && animation.clip != 0)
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
    return doc::playingClip(prop) || (prop.animation && prop.animation->figure);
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

void Session::showAnimation() {
  if(!m_playback.shown)
    return;
  std::shared_ptr<const doc::Scene> shown = detail::animatedAt(*m_doc.scene, m_playback.time);
  if(!shown)
    return;
  // no undo step, and no change to save: a version saved shows its timeline wherever it stands
  if(m_doc.scene == m_saved)
    m_saved = shown;
  m_doc.scene    = std::move(shown);
  m_versionSince = Clock::now();
  drawScene();
  const auto now = Clock::now();
  if(!m_playback.playing || now - m_toldPlaying >= kPlayingRefresh) {
    m_toldPlaying = now;
    documentChanged();
  }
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
  showAnimation();
  if(!m_playback.playing)
    documentChanged();  // stopped at its end: what shows the document reads where
  animationChanged();
}

void Session::play() {
  const float end = timelineEnd();
  if(end <= 0.0f || !animated())
    return;
  if(m_playback.time >= end - kAtEnd && !m_playback.loop)
    m_playback.time = 0.0f;
  m_playback.playing = true;
  m_playback.shown   = true;
  m_playedAt         = Clock::now();
  showAnimation();
  animationChanged();
}

void Session::pause() {
  if(!m_playback.playing)
    return;
  m_playback.playing = false;
  documentChanged();  // where it stopped, read in full
  animationChanged();
}

void Session::seek(float time) {
  m_playback.playing = false;
  m_playback.time    = std::clamp(time, 0.0f, timelineEnd());
  m_playback.shown   = true;
  showAnimation();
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
  // what moves back at rest, as no undo step (the old app's Stop)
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
    }
    if(next.pose == prop.pose && next.shaping == prop.shaping)
      continue;
    if(!rest)
      rest = std::make_shared<doc::Scene>(*m_doc.scene);
    rest->props[i] = std::move(next);
  }
  if(rest) {
    if(m_doc.scene == m_saved)
      m_saved = rest;
    m_doc.scene    = std::move(rest);
    m_versionSince = Clock::now();
    drawScene();
    documentChanged();
  }
  animationChanged();
}

void Session::setPlaybackOptions(float speed, bool loop, float fps) {
  m_playback.speed = std::clamp(speed, kSlowest, kFastest);
  m_playback.loop  = loop;
  m_playback.fps   = std::clamp(fps, kFewestFps, kMostFps);
  animationChanged();
}

void Session::setTimelineLength(float seconds) {
  m_playback.length = std::clamp(seconds, kShortestLength, kLongestLength);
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
    // an edit of its animation itself (a key set, a clip chosen) isn't keyed again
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
    if(animation && animation->figure && animation->figure->clip)
      for(const daz::BoneCurve& c : animation->figure->clip->bones)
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
  doc::Animation animation = prop->animation ? *prop->animation : doc::Animation{};
  if(animation.clip == clip)
    return;
  animation.clip = clip;
  doc::Prop next = *prop;
  next.animation = std::make_shared<const doc::Animation>(std::move(animation));
  if(!doc::playingClip(next))
    next.pose.clear();  // none plays: the model's own pose
  const std::string label = clip == doc::kNoClip ?
                                std::format("Stop {}'s clip", prop->name) :
                                std::format("Play {} on {}", prop->model->clips[size_t(clip)].name, prop->name);
  edit(doc::withProp(*m_doc.scene, next), label);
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
    toUiUnlessStopped(stop, [this, id, figure, name, file, library, clip, asked, error = read ? std::string() : read.error()] {
      --m_importsUnderWay;
      updateLoading();
      if(!clip) {
        LOGW("Session: %s\n", error.c_str());
        m_errors.push_back(error);
        return;
      }
      putAnimation(id, figure, name, file, library, clip, true, asked);
    });
  });
}

void Session::putAnimation(uint32_t                                   id,
                           std::shared_ptr<const daz::EditableFigure> figure,
                           std::string                                name,
                           std::string                                file,
                           std::filesystem::path                      library,
                           std::shared_ptr<const daz::FigureClip>     clip,
                           bool                                       play,
                           uint64_t                                   asked) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || prop->figure != figure || !prop->shaping) {
    m_errors.push_back(std::format("{}: its figure has left the scene", name));
    return;
  }
  if(clip->bones.empty() && clip->dials.empty()) {
    std::string said = std::format("{}: nothing in this animation matches {}.", name, prop->name);
    m_notices.push_back({.about = Notice::About::Animation, .text = said});
    m_errors.push_back(std::move(said));
    return;
  }
  auto animation =
      std::make_shared<doc::FigureAnimation>(doc::FigureAnimation{.name = name, .clip = clip, .duration = clip->duration});
  if(library.empty())
    animation->asset = file;
  else {
    animation->file    = library / std::filesystem::path(std::u8string(file.begin(), file.end()));
    animation->library = library;
  }
  // where its channels stand without the animation on now: what Rest pose and taking it off put back
  daz::ShapeValues now = *prop->shaping;
  if(prop->animation && prop->animation->figure)
    putBack(now, *figure, *prop->animation->figure);
  const daz::PoseRig&    rig = figure->poseRig();
  const daz::PoseReading reading(now, rig);
  for(const daz::BoneCurve& c : clip->bones)
    if(const daz::PoseBone* bone = rig.find(c.bone))
      if(const daz::PoseAxis* axis = bone->find(c.motion, c.axis))
        animation->bonesBefore.push_back(
            {.channel = {.bone = bone->id, .motion = uint8_t(c.motion), .axis = uint8_t(c.axis)},
             .value   = reading.value(uint32_t(bone - rig.bones.data()), size_t(axis - bone->axes.data()))});
  for(const auto& [dial, curve] : clip->dials) {
    const auto set = now.dials.find(dial);
    animation->dialsBefore.emplace_back(dial, set != now.dials.end() ? set->second : figure->loadedValue(dial).value_or(0.0f));
  }
  doc::Animation with = prop->animation ? *prop->animation : doc::Animation{};
  with.figure         = std::move(animation);
  doc::Prop next      = *prop;
  next.animation      = std::make_shared<const doc::Animation>(std::move(with));
  // the pose it shows: its start when it plays, its end held (a pose preset's last frame)
  const float                       time  = play ? 0.0f : clip->duration;
  std::shared_ptr<const doc::Scene> scene = doc::withProp(*m_doc.scene, next);
  if(auto shown = detail::animatedAt(*scene, time))
    scene = std::move(shown);
  m_playback.time    = time;
  m_playback.playing = play;
  m_playback.shown   = true;
  m_playedAt         = Clock::now();
  editLanded(std::move(scene), std::format("Put {} on {}", name, prop->name), asked, ownStep);
  // said as the old app said it: played from Import; held from the Library as its pose preset was put on
  const doc::Prop*  on    = m_doc.scene->find(id);
  const std::string owner = on ? on->name : std::string();
  const std::string fitted =
      clip->madeFor.empty() ? std::string() : std::format(", fitted from the {} it was made for", clip->madeFor);
  const std::string skipped = clip->skipped == 0 ?
                                  std::string() :
                                  std::format("{} of its controls aren't on this figure and were skipped.", clip->skipped);
  std::string said;
  if(play)
    said = std::format("Playing {} on {} ({:.1f} s){}. The Animation tab has its controls.{}{}", name, owner,
                       clip->duration, fitted, skipped.empty() ? "" : " ", skipped);
  else if(!skipped.empty())
    said = std::format("Applied {} at its last frame{}. {}", name, fitted, skipped);
  else
    said = std::format("Applied {} to {} at its last frame{}", name, owner, fitted);
  LOGI("Session: %s\n", said.c_str());
  m_notices.push_back({.about = play ? Notice::About::Animation : Notice::About::PosePreset, .text = std::move(said)});
  animationChanged();
}

bool Session::takePresetClip(uint32_t                                   id,
                             std::shared_ptr<const daz::EditableFigure> figure,
                             const std::string&                         name,
                             const std::string&                         file,
                             const std::filesystem::path&               library,
                             std::shared_ptr<const daz::FigureClip>     clip,
                             uint64_t                                   asked) {
  if(!clip)
    return false;
  // its keys run over time: held as the figure's animation, at its end, which is the pose the file sets
  if(clip->animated) {
    putAnimation(id, std::move(figure), name, file, library, std::move(clip), false, asked);
    return true;
  }
  // a still pose made for another Genesis: its last frame, retargeted, and not held
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || prop->figure != figure || !prop->shaping)
    return false;
  auto values = std::make_shared<daz::ShapeValues>(*prop->shaping);
  daz::applyPose(*values, figure->poseRig(), clip->poseAt(clip->duration));
  for(const auto& [dial, value] : clip->dialsAt(clip->duration))
    setDial(*values, *figure, dial, value);
  std::string said = std::format("Applied {} to {}, fitted from the {} it was made for", name, prop->name, clip->madeFor);
  if(clip->skipped > 0)
    said += std::format(". {} of its controls aren't on this figure and were skipped.", clip->skipped);
  LOGI("Session: %s\n", said.c_str());
  m_notices.push_back({.about = Notice::About::PosePreset, .text = std::move(said)});
  if(*values == *prop->shaping)
    return true;
  doc::Prop next = *prop;
  next.shaping   = std::move(values);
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

void Session::takeTimeline(const io::SceneFile* file) {
  // the version opened, held: shown at its time, the document's version is another
  const std::shared_ptr<const doc::Scene> opened = m_doc.scene;
  const doc::Scene&                       scene  = *opened;
  // where it stood and whether it played, as the file keeps it: its timeline, else its first figure's
  // DAZ animation (the old app's); how it plays stays as it was where the file doesn't say
  bool                                      figures = false;
  std::optional<io::SceneAnimation::Figure> first;
  if(file)
    for(const io::SceneProp& prop : file->props)
      if(prop.animation && prop.animation->figure) {
        figures = true;
        if(!first)
          first = *prop.animation->figure;
      }
  m_playback.time    = 0.0f;
  m_playback.playing = m_playOnOpen && animated();
  m_playback.length  = Playback::kDefaultLength;
  if(file && file->playback) {
    m_playback.time    = file->playback->time;
    m_playback.playing = file->playback->playing;
    m_playback.length  = std::clamp(file->playback->length, kShortestLength, kLongestLength);
    setPlaybackOptions(file->playback->speed, file->playback->loop, file->playback->fps);
  } else if(first) {
    m_playback.time    = first->time;
    m_playback.playing = first->playing;
  }
  m_playback.shown = figures || animated();
  m_playedAt       = Clock::now();
  showAnimation();
  animationChanged();
  if(!file)
    return;

  // each figure's DAZ animation, read again from its file once its figure is, as the old app put it back
  for(size_t i = 0; i < file->props.size() && i < scene.props.size(); ++i) {
    const io::SceneProp& record = file->props[i];
    const doc::Prop&     prop   = scene.props[i];
    if(!record.animation || !record.animation->figure || !prop.figure)
      continue;
    const io::SceneAnimation::Figure saved = *record.animation->figure;
    // by its library path in the library's folders, else where it is on disk in a content folder of its own
    std::string                      path = saved.asset;
    std::filesystem::path            library;
    std::shared_ptr<daz::AssetStore> store = m_daz;
    if(path.empty() && m_daz)
      if(const auto place = m_daz->library().placeOf(std::filesystem::path(std::u8string(saved.path.begin(), saved.path.end())))) {
        path = place->path;
        if(!place->ours) {
          library                                  = place->root;
          std::vector<std::filesystem::path> roots = {library};
          std::ranges::copy(m_daz->library().roots(), std::back_inserter(roots));
          store = std::make_shared<daz::AssetStore>(daz::Library(std::move(roots)));
        }
      }
    const std::string name = stemOf(path.empty() ? saved.path : path);
    ++m_importsUnderWay;
    postLoad(name, [this, id = prop.id, figure = prop.figure, saved, path, library, name, store](std::stop_token stop) {
      std::string                            problem;
      std::shared_ptr<const daz::FigureClip> clip;
      if(!store || path.empty())
        problem = std::format("{}'s animation {} isn't in a DAZ content library", name,
                              saved.path.empty() ? saved.asset : saved.path);
      else if(const auto read = daz::readPoseFile(*store, path); !read)
        problem = std::format("its animation {}: {}", name, read.error());
      else
        clip = std::make_shared<const daz::FigureClip>(daz::clipOnFigure(*store, *read, path, *figure));
      core::throwIfStopped(stop);
      toUiUnlessStopped(stop, [this, id, figure, saved, path, library, name, clip, problem] {
        --m_importsUnderWay;
        updateLoading();
        if(!problem.empty()) {
          LOGW("Session: %s\n", problem.c_str());
          m_errors.push_back(problem);  // kept all the same, so a save writes it back as it came
        }
        // as the file has it: where its channels stood before it came, over where they stand now
        auto animation = std::make_shared<doc::FigureAnimation>(
            doc::FigureAnimation{.name = name, .asset = saved.asset, .clip = clip, .duration = clip ? clip->duration : 0.0f});
        if(saved.asset.empty()) {
          animation->file    = std::filesystem::path(std::u8string(saved.path.begin(), saved.path.end()));
          animation->library = library;
        }
        for(const io::SceneProp::PoseValue& value : saved.bonesBefore)
          animation->bonesBefore.push_back(
              {.channel = {.bone = value.bone, .motion = uint8_t(value.kind), .axis = uint8_t(value.axis)},
               .value   = value.value});
        animation->dialsBefore = saved.dialsBefore;
        if(clip) {
          const doc::Prop* prop = m_doc.scene->find(id);
          if(prop && prop->figure == figure && prop->shaping) {
            const daz::PoseRig&        rig = figure->poseRig();
            const daz::PoseReading     reading(*prop->shaping, rig);
            std::set<doc::BoneChannel> listed;
            for(const doc::BoneValue& value : animation->bonesBefore)
              listed.insert(value.channel);
            for(const daz::BoneCurve& c : clip->bones)
              if(const daz::PoseBone* bone = rig.find(c.bone))
                if(const daz::PoseAxis* axis = bone->find(c.motion, c.axis);
                   axis && !listed.contains({.bone = bone->id, .motion = uint8_t(c.motion), .axis = uint8_t(c.axis)}))
                  animation->bonesBefore.push_back(
                      {.channel = {.bone = bone->id, .motion = uint8_t(c.motion), .axis = uint8_t(c.axis)},
                       .value   = reading.value(uint32_t(bone - rig.bones.data()), size_t(axis - bone->axes.data()))});
            for(const auto& [dial, curve] : clip->dials)
              if(!std::ranges::contains(animation->dialsBefore, dial, &std::pair<std::string, float>::first)) {
                const auto set = prop->shaping->dials.find(dial);
                animation->dialsBefore.emplace_back(
                    dial, set != prop->shaping->dials.end() ? set->second : figure->loadedValue(dial).value_or(0.0f));
              }
          }
        }
        // into every version with this figure and no DAZ animation on it yet: what it opened as, saved as it is
        std::map<const doc::Scene*, std::shared_ptr<const doc::Scene>> patched;
        const auto patch = [&](const std::shared_ptr<const doc::Scene>& version) -> std::shared_ptr<const doc::Scene> {
          if(!version)
            return version;
          const auto [at, added] = patched.try_emplace(version.get(), version);
          if(!added)
            return at->second;
          const doc::Prop* prop = version->find(id);
          if(!prop || prop->figure != figure || (prop->animation && prop->animation->figure))
            return version;
          doc::Animation with = prop->animation ? *prop->animation : doc::Animation{};
          with.figure         = animation;
          doc::Prop next      = *prop;
          next.animation      = std::make_shared<const doc::Animation>(std::move(with));
          at->second          = doc::withProp(*version, next);
          return at->second;
        };
        const std::shared_ptr<const doc::Scene> current = patch(m_doc.scene);
        m_saved                                         = patch(m_saved);
        m_history.patch(patch);
        if(current != m_doc.scene) {
          m_doc.scene      = current;
          m_versionSince   = Clock::now();
          m_playedAt       = Clock::now();
          m_playback.shown = true;
          showAnimation();
          drawScene();
          documentChanged();
        }
        animationChanged();
      });
    });
  }
  updateLoading();
}

}  // namespace fv::session
