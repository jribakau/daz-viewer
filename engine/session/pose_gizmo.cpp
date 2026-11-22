#include "engine/session/pose_gizmo.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>
#include <tuple>

namespace fv::session {

namespace {
// A centimetre in metres: a move channel's unit (DSON's) in the scene's
constexpr float kCentimetre = 0.01f;
// A ring whose axis is this near across the pointer's ray is seen nearly edge-on: the ray meets its
// plane at a grazing angle, where the angle round it jumps, so a drag along it turns it instead (the
// old renderer's kEdgeOnCos)
constexpr float kEdgeOnCos = 0.35f;
// A ray this near parallel to a plane meets it nowhere useful
constexpr float kGrazing = 1e-4f;
constexpr float kTurn    = 2.0f * std::numbers::pi_v<float>;
// The old renderer's gizmo colours: a muted red, green and blue for x, y and z; and its planes', by the
// axis across them: cyan for YZ, magenta for XZ, yellow for XY
constexpr glm::vec3 kAxisColors[]  = {{0.89f, 0.294f, 0.369f}, {0.45f, 0.819f, 0.263f}, {0.25f, 0.451f, 0.851f}};
constexpr glm::vec3 kPlaneColors[] = {{0.25f, 0.78f, 0.78f}, {0.78f, 0.25f, 0.78f}, {0.78f, 0.78f, 0.25f}};

// `value` in whole steps of `step`; as it is without a step
float snapped(float value, float step) {
  return step > 0.0f ? std::round(value / step) * step : value;
}
}  // namespace

glm::vec3 gizmoAxisColor(int axis) {
  return kAxisColors[std::clamp(axis, 0, 2)];
}

glm::vec3 gizmoPlaneColor(int normal) {
  return kPlaneColors[std::clamp(normal, 0, 2)];
}

std::optional<BoneFrame> boneFrame(const doc::Scene& scene, const doc::Prop& prop, const daz::PoseBone& bone) {
  if(!prop.figure || !prop.model || !prop.shape || bone.bone >= prop.shape->bones.size()
     || bone.bone >= prop.figure->rig().bones.size())
    return std::nullopt;
  const scene::Model& model = *prop.model;
  const uint32_t      node  = bone.bone + 1;  // the model's node 0 holds the figure, its bone n is node n + 1
  if(node >= model.nodes.size())
    return std::nullopt;
  const glm::mat4               toWorld = doc::toWorld(scene, prop);
  const std::vector<glm::mat4>  world   = daz::nodeWorlds(model, prop.pose, toWorld);
  const std::optional<uint32_t> above   = model.nodes[node].parent;
  const glm::mat4&              parent  = above && *above < world.size() ? world[*above] : toWorld;
  const daz::Bone&              rest    = prop.figure->rig().bones[bone.bone];
  const daz::PosedBone&         posed   = prop.shape->bones[bone.bone];
  BoneFrame                     out{.joint       = glm::vec3(world[node][3]),
                                    .orientation = posed.orientation,
                                    .order       = rest.rotationOrder,
                                    .rotation    = posed.channels.rotation,
                                    .own         = rest.channels.rotation};
  for(glm::length_t c = 0; c < 3; ++c) {
    const glm::vec3 column = glm::vec3(parent[c]);
    const float     length = glm::length(column);
    out.parentScale[c]     = length;
    out.parent[c]          = length > 0.0f ? column / length : glm::vec3(c == 0, c == 1, c == 2);
  }
  // what the shape's values set of its rotation, the last of its id or name over its files'
  for(const daz::PoseValue& value : prop.shape->values.pose)
    if((value.bone == bone.id || value.bone == bone.name) && value.motion == daz::Motion::Rotation && value.axis >= 0
       && value.axis < 3)
      out.own[value.axis] = value.value;
  return out;
}

BoneGizmo boneGizmo(const BoneFrame& frame, const daz::PoseBone& bone, bool world, float radius, float width) {
  BoneGizmo out;
  out.gizmo.shown  = true;
  out.gizmo.center = frame.joint;
  out.gizmo.radius = radius;
  out.gizmo.width  = width;
  const bool turns =
      bone.find(daz::Motion::Rotation, 0) || bone.find(daz::Motion::Rotation, 1) || bone.find(daz::Motion::Rotation, 2);
  for(int k = 0; k < 3; ++k) {
    if(world ? !turns : !bone.find(daz::Motion::Rotation, k))
      continue;
    glm::vec3 axis(0.0f);
    axis[k] = 1.0f;
    if(!world)
      axis = glm::normalize(frame.parent * daz::poseChannelAxis(frame.orientation, frame.order, frame.rotation, k));
    out.gizmo.handles.push_back({.kind = scene::Gizmo::Handle::Kind::Ring, .axis = axis, .color = gizmoAxisColor(k)});
    out.roles.push_back({.motion = daz::Motion::Rotation, .axis = k});
  }
  // a move channel moves it along its parent's axis (DSON's translation is in the parent's frame), and
  // two of them across their plane
  for(int k = 0; k < 3; ++k)
    if(bone.find(daz::Motion::Translation, k)) {
      out.gizmo.handles.push_back({.kind = scene::Gizmo::Handle::Kind::Arrow, .axis = frame.parent[k], .color = gizmoAxisColor(k)});
      out.roles.push_back({.motion = daz::Motion::Translation, .axis = k});
    }
  // XY, XZ, YZ (the old renderer's), each with the axis across it
  constexpr int kPlanes[][3] = {{0, 1, 2}, {0, 2, 1}, {1, 2, 0}};
  for(const auto& [a, b, normal] : kPlanes)
    if(bone.find(daz::Motion::Translation, a) && bone.find(daz::Motion::Translation, b)) {
      out.gizmo.handles.push_back(
          {.kind = scene::Gizmo::Handle::Kind::Plane, .axis = frame.parent[a], .across = frame.parent[b], .color = gizmoPlaneColor(normal)});
      out.roles.push_back({.motion = daz::Motion::Translation, .axis = a, .across = b});
    }
  return out;
}

GizmoDrag::GizmoDrag(const daz::PoseBone&    bone,
                     const BoneFrame&        frame,
                     const BoneGizmo&        gizmo,
                     uint32_t                handle,
                     bool                    world,
                     const daz::ShapeValues& values,
                     const scene::RayFrame&  ray,
                     glm::vec2               size,
                     glm::vec2               at)
    : m_bone(bone)
    , m_frame(frame)
    , m_role(handle < gizmo.roles.size() ? gizmo.roles[handle] : BoneGizmo::Role{})
    , m_handle(handle)
    , m_world(world)
    , m_axis(handle < gizmo.gizmo.handles.size() ? gizmo.gizmo.handles[handle].axis : glm::vec3(0.0f, 0.0f, 1.0f))
    , m_pressAt(at) {
  // the channels as the press found them in the document: the user's where they set them, else the
  // bone's files' (the frame's are the last reshape's, which may be behind an edit still being
  // reshaped); and what formulas add to them, as the bone was last posed
  for(int k = 0; k < 3; ++k) {
    const daz::PoseAxis* turn = bone.find(daz::Motion::Rotation, k);
    const daz::PoseAxis* move = bone.find(daz::Motion::Translation, k);
    m_rotation[k]             = turn ? daz::poseValueOf(values, bone, *turn) : frame.own[k];
    m_translation[k]          = move ? daz::poseValueOf(values, bone, *move) : 0.0f;
  }
  m_added                = frame.rotation - frame.own;
  const glm::vec3 eyeRay = scene::rayThrough(ray, size, at);
  if(m_role.motion == daz::Motion::Rotation) {
    std::tie(m_u, m_v) = scene::ringBasis(m_axis);
    m_edgeOn           = std::abs(glm::dot(eyeRay, m_axis)) < kEdgeOnCos;
    // the ring's point nearest the press on screen, and the way the ring goes there as its angle grows
    const float radius = gizmo.gizmo.radius * scene::worldPerHeight(ray, frame.joint);
    m_ringPixels       = std::max(gizmo.gizmo.radius * size.y, 1.0f);
    float nearest      = std::numeric_limits<float>::infinity();
    for(uint32_t s = 0; s < scene::Gizmo::kRingSegments; ++s) {
      const float a0 = kTurn * float(s) / float(scene::Gizmo::kRingSegments);
      const float a1 = kTurn * float(s + 1) / float(scene::Gizmo::kRingSegments);
      const auto p0 = scene::projectToPicture(ray, size, frame.joint + radius * (m_u * std::cos(a0) + m_v * std::sin(a0)));
      const auto p1 = scene::projectToPicture(ray, size, frame.joint + radius * (m_u * std::cos(a1) + m_v * std::sin(a1)));
      if(!p0 || !p1)
        continue;
      if(const float distance = scene::distanceToLine(at, *p0, *p1); distance < nearest && *p0 != *p1) {
        nearest            = distance;
        m_tangent          = glm::normalize(*p1 - *p0);
        const float middle = (a0 + a1) * 0.5f;
        m_from             = m_u * std::cos(middle) + m_v * std::sin(middle);
      }
    }
    if(!m_edgeOn)
      if(const auto angle = ringAngle(ray, size, at)) {
        m_lastAngle = *angle;
        m_from      = m_u * std::cos(*angle) + m_v * std::sin(*angle);
      }
  } else if(m_role.across >= 0) {
    // a plane's: across its two axes
    m_across = handle < gizmo.gizmo.handles.size() ? gizmo.gizmo.handles[handle].across : glm::vec3(0.0f);
    const glm::vec3 between = glm::cross(m_axis, m_across);
    m_planeNormal           = glm::dot(between, between) > 0.0f ? glm::normalize(between) : -eyeRay;
    m_pressHit              = moveHit(ray, size, at).value_or(frame.joint);
  } else {
    // across the arrow, turned to face the eye as near as it can
    const glm::vec3 across = glm::cross(m_axis, glm::cross(eyeRay, m_axis));
    m_planeNormal          = glm::dot(across, across) > 0.0f ? glm::normalize(across) : -eyeRay;
    m_pressHit             = moveHit(ray, size, at).value_or(frame.joint);
  }
}

std::optional<float> GizmoDrag::ringAngle(const scene::RayFrame& ray, glm::vec2 size, glm::vec2 at) const {
  const glm::vec3 way   = scene::rayThrough(ray, size, at);
  const float     along = glm::dot(way, m_axis);
  if(std::abs(along) < kGrazing)
    return std::nullopt;
  const float t = glm::dot(m_frame.joint - ray.eye, m_axis) / along;
  if(!(t > 0.0f))
    return std::nullopt;
  const glm::vec3 off = ray.eye + way * t - m_frame.joint;
  return std::atan2(glm::dot(off, m_v), glm::dot(off, m_u));
}

float GizmoDrag::centimetresOf(int axis, float metres) const {
  const float scale = m_frame.parentScale[axis] * kCentimetre;
  return scale > 0.0f ? metres / scale : 0.0f;
}

std::optional<glm::vec3> GizmoDrag::moveHit(const scene::RayFrame& ray, glm::vec2 size, glm::vec2 at) const {
  const glm::vec3 way   = scene::rayThrough(ray, size, at);
  const float     along = glm::dot(way, m_planeNormal);
  if(std::abs(along) < kGrazing)
    return std::nullopt;
  const float t = glm::dot(m_frame.joint - ray.eye, m_planeNormal) / along;
  return t > 0.0f ? std::optional(ray.eye + way * t) : std::nullopt;
}

std::vector<daz::PoseValue> GizmoDrag::moveTo(const scene::RayFrame& ray, glm::vec2 size, glm::vec2 at, const GizmoOptions& options) {
  std::vector<daz::PoseValue> out;
  const auto                  change = [&](daz::Motion motion, int axis, float value) {
    if(m_bone.find(motion, axis))
      out.push_back({.bone = m_bone.id, .motion = motion, .axis = axis, .value = value});
  };
  if(m_role.motion == daz::Motion::Rotation) {
    if(m_edgeOn)
      m_swept = glm::dot(at - m_pressAt, m_tangent) / m_ringPixels;  // a ring's radius along it is a radian
    else if(const auto angle = ringAngle(ray, size, at)) {
      m_swept += std::remainder(*angle - m_lastAngle, kTurn);  // whole turns kept
      m_lastAngle = *angle;
    }
    m_moved             = true;
    const float degrees = snapped(glm::degrees(m_swept), options.snap ? options.rotateStep : 0.0f);
    m_shown             = glm::radians(degrees);
    if(!m_world) {
      change(daz::Motion::Rotation, m_role.axis, m_rotation[m_role.axis] + degrees);
      return out;
    }
    // about the world's axis: the bone's turn in its parent as the press's channels pose it, turned,
    // taken back into its channels nearest where they were, what formulas add to them left as it was
    const glm::vec3 start = m_rotation + m_added;
    const glm::mat3 about = glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(degrees), m_axis));
    const glm::mat3 was   = daz::poseTurn(m_frame.orientation, m_frame.order, start);
    const glm::mat3 now   = glm::transpose(m_frame.parent) * about * m_frame.parent * was;
    const glm::vec3 total = daz::poseRotationOf(now, m_frame.orientation, m_frame.order, start);
    for(int k = 0; k < 3; ++k)
      change(daz::Motion::Rotation, k, total[k] - m_added[k]);
    return out;
  }
  const auto hit = moveHit(ray, size, at);
  if(!hit)
    return out;
  const float step = options.snap ? options.moveStep : 0.0f;
  if(m_role.across >= 0) {
    // a plane's: along each of its axes as far as the pointer went across it (the parent's axes are
    // square to each other, so each takes its own share)
    const glm::vec3 moved = *hit - m_pressHit;
    change(daz::Motion::Translation, m_role.axis,
           m_translation[m_role.axis] + centimetresOf(m_role.axis, snapped(glm::dot(moved, m_axis), step)));
    change(daz::Motion::Translation, m_role.across,
           m_translation[m_role.across] + centimetresOf(m_role.across, snapped(glm::dot(moved, m_across), step)));
    return out;
  }
  change(daz::Motion::Translation, m_role.axis,
         m_translation[m_role.axis] + centimetresOf(m_role.axis, snapped(glm::dot(*hit - m_pressHit, m_axis), step)));
  return out;
}

std::optional<scene::Gizmo::Arc> GizmoDrag::arc() const {
  if(m_role.motion != daz::Motion::Rotation || !m_moved)
    return std::nullopt;
  return scene::Gizmo::Arc{.ring = m_handle, .from = m_from, .angle = m_shown};
}

std::string GizmoDrag::label() const {
  return std::format("{} {}", m_role.motion == daz::Motion::Rotation ? "Turn" : "Move", m_bone.label);
}

}  // namespace fv::session
