// The session's posing: a click that picks a figure's bone, the rotate handle drawn at its joint and
// dragged, and the eyes turned to the camera (Session's, declared in session.hpp)
#include "engine/session/session.hpp"

#include "engine/daz/editable.hpp"
#include "engine/daz/pose.hpp"
#include "engine/session/pose_gizmo.hpp"

#include <nvutils/logger.hpp>

#include <algorithm>
#include <chrono>
#include <format>

namespace fv::session {

namespace {
// The gizmo's size in the view, in its (logical) pixels: its rings' radius and its lines' width (the
// old renderer's rings were 65 px across a unit of 50)
constexpr float kGizmoRadius = 64.0f;
constexpr float kGizmoWidth  = 2.0f;
// How near a handle a press takes it, in the view's pixels: the old renderer's kRingPickPixels
constexpr float kGizmoReach = 8.0f;
}  // namespace

scene::RayFrame Session::viewRay() const {
  return scene::rayFrame(m_doc.stage.view, m_framing, uint32_t(std::max(m_viewSize.x, 1.0f)),
                         uint32_t(std::max(m_viewSize.y, 1.0f)));
}

void Session::setPosing(bool posing) {
  if(posing == m_posing)
    return;
  m_posing = posing;
  ++m_selectionAsked;  // a bone's pick on its way was asked for in posing
  m_gizmoDrag.reset();
  m_gizmoHot.reset();
  updateGizmo();
}

void Session::selectBone(uint32_t prop, std::optional<uint32_t> bone) {
  ++m_selectionAsked;  // a bone's pick still on its way is older than this choice
  if(!hasProp(prop)) {
    select(0, std::nullopt);
    return;
  }
  if(prop != m_selected || m_selectedNode)
    select(prop, std::nullopt);  // another prop: its bone none until set
  if(bone == m_selectedBone)
    return;
  m_selectedBone = bone;
  m_gizmoHot.reset();
  if(m_selectionListener)
    m_selectionListener();
  documentChanged();  // the Pose tab shows it, and the gizmo is drawn at it
}

void Session::setGizmoOptions(const GizmoOptions& options) {
  m_gizmoOptions = options;
  updateGizmo();
}

bool Session::pickBone(const Display::Pick& pick) {
  const doc::Prop* prop = m_doc.scene->find(pick.prop);
  if(!prop || !prop->figure || !prop->model || !prop->shape)
    return false;
  // the hit in the figure's own space, and its bone found off the UI thread: a pass over its vertices,
  // on a worker of its own, so it doesn't wait behind a reshape
  const glm::vec3 hit   = glm::vec3(glm::inverse(doc::toWorld(*m_doc.scene, *prop)) * glm::vec4(pick.position, 1.0f));
  const uint64_t  asked = ++m_selectionAsked;
  m_picker.post([this, id = prop->id, figure = prop->figure, model = prop->model, pose = prop->pose, hit, asked] {
    const auto                    started = std::chrono::steady_clock::now();
    const std::optional<uint32_t> bone    = daz::pickBone(figure->poseRig(), *model, pose, hit);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    m_toUi([this, id, figure, bone, ms, asked] {
      const doc::Prop* now = m_doc.scene->find(id);
      if(!now || now->figure != figure)
        return;  // gone since, or another document's
      if(asked != m_selectionAsked || !m_posing)
        return;  // the user chose otherwise since the click (another click, a bone from the list, Esc), or stopped posing
      LOGI("Pose: picked %s of %s in %.1f ms\n", bone ? figure->poseRig().bones[*bone].label.c_str() : "no bone",
           now->name.c_str(), ms);
      selectBone(id, bone);
    });
  });
  return true;
}

void Session::updateGizmo() {
  scene::Gizmo shown;
  m_boneGizmo.reset();
  const doc::Prop* prop = m_posing && m_selectedBone ? m_doc.scene->find(m_selected) : nullptr;
  if(prop && prop->figure && *m_selectedBone < prop->figure->poseRig().bones.size() && doc::drawn(*m_doc.scene, *prop)
     && m_viewSize.y > 0.0f) {
    const daz::PoseBone& bone = prop->figure->poseRig().bones[*m_selectedBone];
    if(const auto frame = boneFrame(*m_doc.scene, *prop, bone)) {
      m_boneGizmo = std::make_unique<BoneGizmo>(
          boneGizmo(*frame, bone, m_gizmoOptions.world, kGizmoRadius / m_viewSize.y, kGizmoWidth / m_viewSize.y));
      scene::Gizmo&                 gizmo = m_boneGizmo->gizmo;
      const std::optional<uint32_t> lit   = m_gizmoDrag ? std::optional(m_gizmoDrag->handle()) : m_gizmoHot;
      if(lit && *lit < gizmo.handles.size())
        gizmo.handles[*lit].lit = true;
      if(m_gizmoDrag)
        gizmo.arc = m_gizmoDrag->arc();
      shown = gizmo;
    }
  }
  if(shown == m_gizmoSent)
    return;
  m_gizmoSent = shown;
  m_display.setGizmo(shown);
}

bool Session::hoverGizmo(glm::vec2 at) {
  if(m_gizmoDrag)
    return true;
  std::optional<uint32_t> hot;
  if(m_boneGizmo && m_viewSize.x > 0.0f && m_viewSize.y > 0.0f)
    hot = scene::gizmoHandleAt(m_boneGizmo->gizmo, viewRay(), m_viewSize, at * m_viewSize, kGizmoReach);
  if(hot != m_gizmoHot) {
    m_gizmoHot = hot;
    updateGizmo();
  }
  return hot.has_value();
}

bool Session::pressGizmo(glm::vec2 at) {
  if(!m_boneGizmo || !m_selectedBone || !(m_viewSize.x > 0.0f && m_viewSize.y > 0.0f))
    return false;
  const scene::RayFrame         ray    = viewRay();
  const glm::vec2               pixel  = at * m_viewSize;
  const std::optional<uint32_t> handle = scene::gizmoHandleAt(m_boneGizmo->gizmo, ray, m_viewSize, pixel, kGizmoReach);
  const doc::Prop*              prop   = m_doc.scene->find(m_selected);
  if(!handle || !prop || !prop->figure || !prop->shaping)
    return false;
  const daz::PoseBone& bone  = prop->figure->poseRig().bones[*m_selectedBone];
  const auto           frame = boneFrame(*m_doc.scene, *prop, bone);
  if(!frame)
    return false;
  m_gizmoDrag = std::make_unique<GizmoDrag>(bone, *frame, *m_boneGizmo, *handle, m_gizmoOptions.world, *prop->shaping,
                                            ray, m_viewSize, pixel);
  m_gizmoProp = prop->id;
  ++m_gizmoGesture;
  updateGizmo();
  return true;
}

void Session::dragGizmo(glm::vec2 at) {
  if(!m_gizmoDrag)
    return;
  const std::vector<daz::PoseValue> changes = m_gizmoDrag->moveTo(viewRay(), m_viewSize, at * m_viewSize, m_gizmoOptions);
  // the drag is one step, however long it pauses
  if(!changes.empty())
    setPose(m_gizmoProp, changes, m_gizmoDrag->label(), std::format("pose {} gizmo #{}", m_gizmoProp, m_gizmoGesture),
            doc::History::Merge::Gesture);
  updateGizmo();  // its arc, where the pose didn't change
}

void Session::releaseGizmo() {
  if(!m_gizmoDrag)
    return;
  m_gizmoDrag.reset();
  updateGizmo();
}

void Session::aimEyes(uint32_t id) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->figure || !prop->shaping)
    return;
  std::vector<daz::PoseValue> changes;
  for(const daz::PoseBone& bone : prop->figure->poseRig().bones) {
    if(!daz::isEyeBone(bone.name))
      continue;
    const auto frame = boneFrame(*m_doc.scene, *prop, bone);
    if(!frame)
      continue;
    // its channels' turn to the camera, less what its formulas add (a corrective bending it): the two
    // together land on the aim
    const auto turn =
        daz::aimRotation(frame->orientation, frame->order, frame->parent, frame->joint, m_doc.stage.view.eye, frame->rotation);
    if(!turn)
      continue;
    for(int k = 0; k < 3; ++k)
      if(bone.find(daz::Motion::Rotation, k))
        changes.push_back({.bone   = bone.id,
                           .motion = daz::Motion::Rotation,
                           .axis   = k,
                           .value  = (*turn)[k] - (frame->rotation[k] - frame->own[k])});
  }
  setPose(id, changes, "Eyes on camera");
}

}  // namespace fv::session
