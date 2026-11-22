#include "engine/scene/gizmo.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace fv::scene {

namespace {
// A point this near the eye's plane, or behind it, has no place in the picture
constexpr float kNearestDepth = 1e-6f;
// The dot at a gizmo's centre is drawn as this many lines
constexpr uint32_t kDotSegments = 12;
// An arrow's head: its two strokes back from its tip, each this far from the shaft's line as a share of
// the head's length
constexpr float kHeadSpread = 0.5f;

// The point of `ray`'s picture `point` is at, as projectToPicture, and its depth along the view
std::optional<glm::vec3> projected(const RayFrame& ray, glm::vec2 size, const glm::vec3& point) {
  const glm::vec3 d     = point - ray.eye;
  const float     depth = glm::dot(d, ray.forward);
  if(!(depth > kNearestDepth))
    return std::nullopt;
  // d = depth (forward + x right - y up), x and y -1 to 1 across the picture
  const float x = glm::dot(d, ray.right) / (depth * glm::dot(ray.right, ray.right));
  const float y = -glm::dot(d, ray.up) / (depth * glm::dot(ray.up, ray.up));
  return glm::vec3((x + 1.0f) * 0.5f * size.x, (y + 1.0f) * 0.5f * size.y, depth);
}
}  // namespace

std::optional<glm::vec2> projectToPicture(const RayFrame& ray, glm::vec2 size, const glm::vec3& point) {
  const auto at = projected(ray, size, point);
  return at ? std::optional(glm::vec2(*at)) : std::nullopt;
}

glm::vec3 rayThrough(const RayFrame& ray, glm::vec2 size, glm::vec2 at) {
  const glm::vec2 ndc = at / size * 2.0f - 1.0f;
  return glm::normalize(ray.forward + ndc.x * ray.right - ndc.y * ray.up);
}

float worldPerHeight(const RayFrame& ray, const glm::vec3& point) {
  // the picture's height is 2 across in its y, which is |up| per unit of depth
  return 2.0f * glm::length(ray.up) * std::max(glm::dot(point - ray.eye, ray.forward), kNearestDepth);
}

std::pair<glm::vec3, glm::vec3> ringBasis(const glm::vec3& axis) {
  // across the axis and the world's X, or its Y for an axis near X: never parallel to it
  constexpr float kNearX = 0.9f;
  const glm::vec3 a      = glm::normalize(axis);
  const glm::vec3 other  = std::abs(a.x) < kNearX ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
  const glm::vec3 u      = glm::normalize(glm::cross(other, a));
  return {u, glm::cross(a, u)};
}

std::vector<GizmoLine> gizmoLines(const Gizmo& gizmo, const RayFrame& ray, glm::vec2 size) {
  std::vector<GizmoLine> out;
  if(!gizmo.shown || !projected(ray, size, gizmo.center))
    return out;
  const float     radius = gizmo.radius * worldPerHeight(ray, gizmo.center);
  const glm::vec3 toEye  = ray.eye - gizmo.center;
  // a polyline through the world's `points`, each line of it as `part` and `handle` say: a line with a
  // point behind the eye is left out; `farSide` marks the lines behind the centre as seen from the eye
  const auto polyline = [&](const std::vector<glm::vec3>& points, GizmoLine::Part part, uint32_t handle, bool farSide) {
    for(size_t p = 0; p + 1 < points.size(); ++p) {
      const auto a = projected(ray, size, points[p]);
      const auto b = projected(ray, size, points[p + 1]);
      if(!a || !b)
        continue;
      const glm::vec3 middle = (points[p] + points[p + 1]) * 0.5f - gizmo.center;
      out.push_back(
          {.from = glm::vec2(*a), .to = glm::vec2(*b), .part = part, .handle = handle, .behind = farSide && glm::dot(middle, toEye) < 0.0f});
    }
  };
  const auto circle = [&](const glm::vec3& axis, float r, uint32_t segments, float from, float angle) {
    const auto [u, v] = ringBasis(axis);
    std::vector<glm::vec3> points;
    for(uint32_t s = 0; s <= segments; ++s) {
      const float t = from + angle * float(s) / float(segments);
      points.push_back(gizmo.center + r * (u * std::cos(t) + v * std::sin(t)));
    }
    return points;
  };
  constexpr float kTurn = 2.0f * std::numbers::pi_v<float>;
  for(uint32_t h = 0; h < gizmo.handles.size(); ++h) {
    const Gizmo::Handle& handle = gizmo.handles[h];
    if(handle.kind == Gizmo::Handle::Kind::Ring) {
      polyline(circle(handle.axis, radius, Gizmo::kRingSegments, 0.0f, kTurn), GizmoLine::Part::Handle, h, true);
      continue;
    }
    if(handle.kind == Gizmo::Handle::Kind::Plane) {
      const std::array<glm::vec3, 4> corners = gizmoPlaneCorners(gizmo, handle, radius);
      polyline({corners[0], corners[1], corners[2], corners[3], corners[0]}, GizmoLine::Part::Handle, h, false);
      continue;
    }
    // an arrow: its shaft, then the two strokes of its head, back from its tip across the view
    const glm::vec3 tip  = gizmo.center + handle.axis * radius * Gizmo::kArrowLength;
    const glm::vec3 back = tip - handle.axis * radius * Gizmo::kArrowHead;
    glm::vec3       side = glm::cross(handle.axis, toEye);
    side = glm::dot(side, side) > 0.0f ? glm::normalize(side) * radius * Gizmo::kArrowHead * kHeadSpread : glm::vec3(0.0f);
    polyline({gizmo.center, tip}, GizmoLine::Part::Handle, h, false);
    polyline({back + side, tip, back - side}, GizmoLine::Part::Handle, h, false);
  }
  // the turn under way: the arc it swept on its ring, and the spokes to its ends
  if(gizmo.arc && gizmo.arc->ring < gizmo.handles.size()) {
    const Gizmo::Arc& arc  = *gizmo.arc;
    const glm::vec3   axis = gizmo.handles[arc.ring].axis;
    const auto [u, v]      = ringBasis(axis);
    const float start      = std::atan2(glm::dot(arc.from, v), glm::dot(arc.from, u));
    const auto  segments   = uint32_t(std::clamp(std::ceil(std::abs(arc.angle) / kTurn * float(Gizmo::kRingSegments)),
                                                 1.0f, float(Gizmo::kRingSegments)));
    // more than a whole turn is drawn as one
    const float            swept  = std::clamp(arc.angle, -kTurn, kTurn);
    std::vector<glm::vec3> points = circle(axis, radius, segments, start, swept);
    polyline({gizmo.center, points.front()}, GizmoLine::Part::Arc, arc.ring, false);
    polyline({gizmo.center, points.back()}, GizmoLine::Part::Arc, arc.ring, false);
    polyline(points, GizmoLine::Part::Arc, arc.ring, false);
  }
  // the dot at the joint, as the view faces it
  const glm::vec3 facing = glm::dot(toEye, toEye) > 0.0f ? glm::normalize(toEye) : -ray.forward;
  polyline(circle(facing, radius * Gizmo::kDotRadius, kDotSegments, 0.0f, kTurn), GizmoLine::Part::Dot, 0, false);
  return out;
}

std::array<glm::vec3, 4> gizmoPlaneCorners(const Gizmo& gizmo, const Gizmo::Handle& handle, float radius) {
  const float inner = radius * (Gizmo::kPlaneOffset - Gizmo::kPlaneSide * 0.5f);
  const float outer = radius * (Gizmo::kPlaneOffset + Gizmo::kPlaneSide * 0.5f);
  const auto at = [&](float along, float across) { return gizmo.center + handle.axis * along + handle.across * across; };
  return {at(inner, inner), at(outer, inner), at(outer, outer), at(inner, outer)};
}

float distanceToLine(glm::vec2 at, glm::vec2 a, glm::vec2 b) {
  const glm::vec2 ab     = b - a;
  const float     length = glm::dot(ab, ab);
  const float     t      = length > 0.0f ? std::clamp(glm::dot(at - a, ab) / length, 0.0f, 1.0f) : 0.0f;
  return glm::length(at - (a + t * ab));
}

std::optional<uint32_t> gizmoHandleAt(const Gizmo& gizmo, const RayFrame& ray, glm::vec2 size, glm::vec2 at, float reach) {
  std::optional<uint32_t> found;
  float                   nearest = reach;
  // a line in front wins over one behind it as near: the ring the eye sees there, by this many pixels
  constexpr float kBehindPenalty = 1.0f;
  for(const GizmoLine& line : gizmoLines(gizmo, ray, size)) {
    if(line.part != GizmoLine::Part::Handle)
      continue;
    const float distance = distanceToLine(at, line.from, line.to) + (line.behind ? kBehindPenalty : 0.0f);
    if(distance <= nearest) {
      nearest = distance;
      found   = line.handle;
    }
  }
  // a plane's square takes a press anywhere inside it, over a line near it
  if(!gizmo.shown || !projected(ray, size, gizmo.center))
    return found;
  const float radius = gizmo.radius * worldPerHeight(ray, gizmo.center);
  for(uint32_t h = 0; h < gizmo.handles.size(); ++h) {
    if(gizmo.handles[h].kind != Gizmo::Handle::Kind::Plane)
      continue;
    const std::array<glm::vec3, 4> square = gizmoPlaneCorners(gizmo, gizmo.handles[h], radius);
    std::array<glm::vec2, 4>       corners{};
    bool                           seen = true;
    for(size_t c = 0; c < corners.size() && seen; ++c) {
      const auto corner = projectToPicture(ray, size, square[c]);
      seen              = corner.has_value();
      corners[c]        = corner.value_or(glm::vec2(0.0f));
    }
    // inside a convex outline: on the same side of each of its sides, whichever way round it goes
    float sides[4] = {};
    for(size_t c = 0; c < corners.size(); ++c) {
      const glm::vec2 edge = corners[(c + 1) % corners.size()] - corners[c];
      const glm::vec2 to   = at - corners[c];
      sides[c]             = edge.x * to.y - edge.y * to.x;
    }
    const bool inside = std::ranges::all_of(sides, [](float s) { return s >= 0.0f; })
                        || std::ranges::all_of(sides, [](float s) { return s <= 0.0f; });
    if(seen && inside)
      return h;
  }
  return found;
}

}  // namespace fv::scene
