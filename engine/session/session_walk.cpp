// Walking a DAZ figure by the keys (View › Walk the figure): a third-person character on the stage, its
// gaits mixed by its pace, the view following it from behind
#include "engine/session/session_walk.hpp"

#include "engine/daz/pose.hpp"
#include "engine/scene/math.hpp"

#include <nvutils/logger.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <span>

namespace fv::session {

namespace {
using Clock = std::chrono::steady_clock;

// A rig's centimetre in metres, at the figure's own size
constexpr float kMetresPerCentimetre = 0.01f;
// The longest step of a walk, seconds: a frame that took longer (a stall, a dialog) moves the figure on by
// this much, so it doesn't leap across the stage
constexpr float kLongestWalkStep = 0.1f;
// The view following a walked figure: how soon it catches up with it (seconds to close most of the way: on
// a short leash, steady through a step's sway); how far behind it starts, in the figure's hip heights (3.4:
// some 3 m behind a grown figure, the whole of it in a 50 mm view); how far over the level it looks down;
// and how high on the figure it looks, in its hip heights (its chest)
constexpr float kFollowTime    = 0.15f;
constexpr float kFollowHips    = 3.4f;
constexpr float kFollowPitch   = 10.0f * scene::kDegree;
constexpr float kChestOverHips = 1.45f;
// A direction on the ground shorter than this has none
constexpr float kNoDirection = 1e-4f;
const glm::vec3 kUp(0.0f, 1.0f, 0.0f);
}  // namespace

namespace detail {

scene::Transform walkedPlacement(const Walk& walk) {
  const glm::mat4 world = glm::translate(glm::mat4(1.0f), walk.walker.position)
                          * glm::mat4_cast(glm::angleAxis(walk.walker.heading, kUp)) * glm::scale(glm::mat4(1.0f), walk.scale);
  const glm::mat4  local = glm::inverse(walk.parentWorld) * world;
  scene::Transform out;
  out.translation = glm::vec3(local[3]);
  out.scale = glm::vec3(glm::length(glm::vec3(local[0])), glm::length(glm::vec3(local[1])), glm::length(glm::vec3(local[2])));
  const glm::mat3 turned(glm::vec3(local[0]) / out.scale.x, glm::vec3(local[1]) / out.scale.y,
                         glm::vec3(local[2]) / out.scale.z);
  out.setRotation(glm::normalize(glm::quat_cast(turned)));
  return out;
}

std::vector<daz::PoseValue> walkedPose(const Walk& walk) {
  const daz::GaitRig& rig      = *walk.rig;
  const GaitShares    shares   = gaitShares(walk.walker, walk.tuning);
  const daz::GaitPose striding = daz::mixGaitPoses(rig.pose(daz::Gait::Walk, walk.walker.stride),
                                                   rig.pose(daz::Gait::Run, walk.walker.stride), shares.run);
  return rig.values(rig.grounded(daz::mixGaitPoses(rig.pose(daz::Gait::Idle, walk.walker.idle), striding, shares.stride)));
}

}  // namespace detail

bool Session::moving() const {
  return m_playback.playing || m_walk != nullptr;
}

uint32_t Session::walking() const {
  return m_walk ? m_walk->prop : 0;
}

bool Session::startWalking(uint32_t id) {
  stopWalking();
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->figure || !prop->shaping || !prop->model) {
    m_notices.push_back({.about = Notice::About::Walk, .text = "Select a DAZ figure to walk it."});
    return false;
  }
  // its joints where its shape stands them
  std::span<const daz::PosedBone> shaped;
  if(prop->shape)
    shaped = prop->shape->bones;
  std::optional<daz::GaitRig> rig = daz::GaitRig::of(prop->figure->rig(), prop->figure->poseRig(), shaped);
  if(!rig) {
    m_notices.push_back({.about = Notice::About::Walk, .text = std::format("{} has no hip, legs and feet to walk on.", prop->name)});
    return false;
  }
  // the timeline stops; the view is the free one, which follows the figure
  pause();
  if(m_viewCamera != 0)
    lookThrough(0);
  prop = m_doc.scene->find(id);
  if(!prop)
    return false;

  auto walk             = std::make_unique<detail::Walk>();
  walk->prop            = id;
  walk->rig             = std::make_shared<const daz::GaitRig>(std::move(*rig));
  walk->before          = *prop;
  walk->startScene      = m_doc.scene;
  walk->startMark       = m_history.mark();
  const glm::mat4 world = doc::toWorld(*m_doc.scene, *prop);
  walk->parentWorld     = world * glm::inverse(prop->placement.matrix());
  walk->scale = glm::vec3(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])));
  walk->metresPerUnit = kMetresPerCentimetre * walk->scale.y;
  // its paces its own: a stride a cycle at its gaits' own cadence
  walk->walkStride       = walk->rig->stride(daz::Gait::Walk) * walk->metresPerUnit;
  walk->runStride        = walk->rig->stride(daz::Gait::Run) * walk->metresPerUnit;
  walk->tuning.walkSpeed = walk->walkStride / daz::gaitCycle(daz::Gait::Walk);
  walk->tuning.runSpeed  = walk->runStride / daz::gaitCycle(daz::Gait::Run);
  // from where it stands, facing where it faces on the ground
  walk->walker.position = glm::vec3(world[3]);
  const glm::vec3 ahead = glm::vec3(world[2]);
  walk->walker.heading  = glm::length(glm::vec2(ahead.x, ahead.z)) > kNoDirection ? std::atan2(ahead.x, ahead.z) : 0.0f;
  // the channels its gaits move, as they stand, which stopping puts back
  const daz::PoseRig& poses = prop->figure->poseRig();
  for(const daz::PoseValue& value : walk->rig->values(daz::GaitPose{}))
    if(const daz::PoseBone* bone = poses.find(value.bone))
      if(const daz::PoseAxis* axis = bone->find(value.motion, value.axis))
        walk->channels.push_back(
            {.bone = value.bone, .motion = value.motion, .axis = value.axis, .value = daz::poseValueOf(*prop->shaping, *bone, *axis)});
  walk->last = Clock::now();
  m_walk     = std::move(walk);
  LOGI("Session: walking %s: a walk at %.2f m/s, a light run at %.2f m/s\n", prop->name.c_str(),
       m_walk->tuning.walkSpeed, m_walk->tuning.runSpeed);
  m_notices.push_back({.about = Notice::About::Walk,
                       .text = std::format("Walking {}: W A S D or the arrows to walk, Shift to run, drag to look around, Esc to stop.",
                                           prop->name)});
  followWalker(0.0f, true);  // behind it
  stepWalking(0.0f);         // standing at ease
  if(m_walkListener)
    m_walkListener();
  return true;
}

void Session::stopWalking() {
  endWalk(true);
}

void Session::endWalk(bool record) {
  if(!m_walk)
    return;
  // gone before anything below edits, which mustn't step it again
  const std::unique_ptr<detail::Walk> walk = std::move(m_walk);
  const doc::Prop*                    prop = record ? m_doc.scene->find(walk->prop) : nullptr;
  if(prop && prop->figure && prop->shaping) {
    // in the pose it had as it set off: the channels its gaits moved as they stood (what else was set
    // meanwhile, a dial, stays)
    doc::Prop back   = *prop;
    auto      values = std::make_shared<daz::ShapeValues>(*prop->shaping);
    daz::applyPose(*values, prop->figure->poseRig(), walk->channels);
    back.shaping = std::move(values);
    if(prop->figure == walk->before.figure && *back.shaping == *walk->before.shaping) {
      // shaped as it was: its model then, which needs no reshape
      back.shaping = walk->before.shaping;
      back.model   = walk->before.model;
      back.pose    = walk->before.pose;
      back.shape   = walk->before.shape;
    }
    const scene::Transform went = prop->placement;
    const std::string      name = prop->name;
    back.placement              = walk->before.placement;
    const bool moved            = !(went == back.placement);
    if(!moved && m_history.mark() == walk->startMark && back.shaping == walk->before.shaping) {
      // it went nowhere and nothing was edited meanwhile: the document as it was, saved or not
      m_doc.scene = walk->startScene;
    } else {
      // where it set off from is what an undo goes back to (no step of its own), and where it went one step
      m_doc.scene = doc::withProp(*m_doc.scene, back);
      if(moved) {
        doc::Prop there = back;
        there.placement = went;
        edit(doc::withProp(*m_doc.scene, there), std::format("Walk {}", name));
      }
    }
    m_versionSince = Clock::now();
    drawScene();
  }
  documentChanged();  // what shows the document reads it in full again
  if(m_walkListener)
    m_walkListener();
}

void Session::setWalkInput(const WalkInput& input) {
  if(m_walk)
    m_walk->input = input;
}

void Session::tickWalking() {
  if(!m_walk)
    return;
  const auto  now     = Clock::now();
  const float seconds = std::min(std::chrono::duration<float>(now - m_walk->last).count(), kLongestWalkStep);
  m_walk->last        = now;
  stepWalking(seconds);
}

void Session::stepWalking(float seconds) {
  if(!m_walk)
    return;
  detail::Walk&    walk = *m_walk;
  const doc::Prop* prop = m_doc.scene->find(walk.prop);
  if(!prop || !prop->figure || !prop->shaping) {
    endWalk(false);  // it left the scene
    return;
  }
  // the way the keys ask, on the ground, as the view looks: ahead away from it, right to its right
  const glm::vec3 look  = m_camera.target() - m_camera.eye();
  glm::vec2       ahead = glm::vec2(look.x, look.z);
  ahead                 = glm::length(ahead) > kNoDirection ? glm::normalize(ahead) : facing(walk.walker.heading);
  const glm::vec2 right(-ahead.y, ahead.x);
  glm::vec2       way = right * walk.input.move.x + ahead * walk.input.move.y;
  if(glm::length(way) > 1.0f)
    way = glm::normalize(way);
  stepWalker(walk.walker, {.way = way, .run = walk.input.run}, seconds, walk.tuning, walk.walkStride, walk.runStride,
             daz::gaitCycle(daz::Gait::Idle));
  // its pose and where it stands, as no undo step (the timeline's frames' way); its model is reshaped to
  // the newest pose as fast as it can be, and placed at once
  doc::Prop next    = *prop;
  auto      shaping = std::make_shared<daz::ShapeValues>(*prop->shaping);
  daz::applyPose(*shaping, prop->figure->poseRig(), detail::walkedPose(walk));
  if(!(*shaping == *prop->shaping))
    next.shaping = std::move(shaping);
  next.placement = detail::walkedPlacement(walk);
  if(next.shaping != prop->shaping || !(next.placement == prop->placement)) {
    m_doc.scene    = doc::withProp(*m_doc.scene, next);
    m_versionSince = Clock::now();
    drawScene();
    documentShown();
  }
  followWalker(seconds, false);
}

void Session::followWalker(float seconds, bool jump) {
  detail::Walk&   walk  = *m_walk;
  const float     hips  = walk.rig->hipHeight() * walk.metresPerUnit;
  const glm::vec3 chest = walk.walker.position + kUp * (hips * kChestOverHips);
  if(jump) {
    // behind it and a little above, looking at its chest
    walk.lookAt              = chest;
    const glm::vec2   behind = -facing(walk.walker.heading);
    scene::CameraView view   = m_camera.view();
    view.target              = chest;
    view.eye = chest
               + glm::vec3(behind.x * std::cos(kFollowPitch), std::sin(kFollowPitch), behind.y * std::cos(kFollowPitch))
                     * (hips * kFollowHips);
    m_camera.setView(view);
  } else {
    // after it, as it was left turned and as far (a drag orbits it, the wheel dollies)
    walk.lookAt += (chest - walk.lookAt) * (1.0f - std::exp(-seconds / kFollowTime));
    m_camera.follow(walk.lookAt);
  }
  viewMoved();
}

}  // namespace fv::session
