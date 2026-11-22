#include "engine/scene/markers.hpp"

#include "engine/scene/gizmo.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace fv::scene {

namespace {
// A line is cut this far in front of the eye's plane, metres along the view: nearer, its projection
// runs off to infinity
constexpr float kNearCut = 1e-3f;
// The old renderer's helpers' shapes (fv_host_props.cpp drawHelpers), each in shares of the marker's size
constexpr float kFrustumDepth   = 1.2f;   // a camera's pyramid, from its eye to its picture
constexpr float kUpTipHeight    = 1.6f;   // its triangle's tip above the picture's middle, in half heights
constexpr float kUpBaseHeight   = 1.1f;   // and its base
constexpr float kUpBaseHalf     = 0.4f;   // its base's half width, in half widths
constexpr float kStarArm        = 0.35f;  // a point light's arms
constexpr float kStarDiagonal   = 0.6f;   // its diagonal arms, as a share of the others
constexpr float kBeamLength     = 1.6f;   // a spot's cone, and a directional light's arrow
constexpr float kArrowHead      = 0.3f;   // the arrow's head, and the ring round its tail
constexpr float kArrowHeadWidth = 0.6f;   // the head's strokes out from the shaft, as a share of its length
constexpr float kNarrowestCone  = 0.01f;  // a spot's cone is drawn this wide at the least, radians
constexpr float kWidestCone     = 1.5f;   // and this wide at the most: wider runs off to the horizon
constexpr int   kConeSegments   = 24;     // the cone's rim
constexpr int   kConeSpokeEvery = 6;      // a spoke from the light to every sixth point of it
constexpr int   kRingSegments   = 16;     // the directional light's ring
// A camera's marker for a frame this wide or narrower is its film's width; wider, its height shrinks
constexpr float kFilmMm = Lens::kFilmMm;

// The marker's axes in the world, unit length (its prop's scale left out), and its anchor
struct Frame {
  glm::vec3 at, x, y, z;
};
Frame frameOf(const glm::mat4& toWorld) {
  const auto unit = [](const glm::vec4& v, const glm::vec3& otherwise) {
    const glm::vec3 axis(v);
    return glm::length(axis) > 0.0f ? glm::normalize(axis) : otherwise;
  };
  return {glm::vec3(toWorld[3]), unit(toWorld[0], {1, 0, 0}), unit(toWorld[1], {0, 1, 0}), unit(toWorld[2], {0, 0, 1})};
}

// Where `point` falls in the picture, x and y in pixels, z its depth along the view
glm::vec3 projected(const RayFrame& ray, glm::vec2 size, const glm::vec3& point, float depth) {
  const glm::vec3 d = point - ray.eye;
  const float     x = glm::dot(d, ray.right) / (depth * glm::dot(ray.right, ray.right));
  const float     y = -glm::dot(d, ray.up) / (depth * glm::dot(ray.up, ray.up));
  return {(x + 1.0f) * 0.5f * size.x, (y + 1.0f) * 0.5f * size.y, depth};
}

// The world's line from `a` to `b` as a line of the picture, cut where it passes in front of the eye;
// false when all of it is behind
bool lineAcross(const RayFrame& ray, glm::vec2 size, glm::vec3 a, glm::vec3 b, glm::vec2& from, glm::vec2& to) {
  const glm::vec3 forward = glm::normalize(ray.forward);
  float           da = glm::dot(a - ray.eye, forward), db = glm::dot(b - ray.eye, forward);
  if(da < kNearCut && db < kNearCut)
    return false;
  if(da < kNearCut) {
    a  = glm::mix(a, b, (kNearCut - da) / (db - da));
    da = kNearCut;
  } else if(db < kNearCut) {
    b  = glm::mix(b, a, (kNearCut - db) / (da - db));
    db = kNearCut;
  }
  // depth along the unnormalised forward, as the projection reads it
  const float scale = glm::length(ray.forward);
  from              = glm::vec2(projected(ray, size, a, da / scale));
  to                = glm::vec2(projected(ray, size, b, db / scale));
  return true;
}
}  // namespace

float markerSize(const Marker& marker, const glm::vec3& eye) {
  return std::clamp(glm::distance(glm::vec3(marker.toWorld[3]), eye) * Marker::kScreenShare, Marker::kLeastSize, Marker::kMostSize);
}

std::vector<MarkerLine> markerLines(std::span<const Marker> markers, const RayFrame& ray, glm::vec2 size) {
  std::vector<MarkerLine> out;
  for(uint32_t m = 0; m < markers.size(); ++m) {
    const Marker& marker = markers[m];
    const Frame   f      = frameOf(marker.toWorld);
    const float   scale  = markerSize(marker, ray.eye);
    const auto    line   = [&](const glm::vec3& a, const glm::vec3& b) {
      MarkerLine drawn{.marker = m};
      if(lineAcross(ray, size, a, b, drawn.from, drawn.to))
        out.push_back(drawn);
    };
    const auto ring = [&](const glm::vec3& centre, float radius, int segments, int spokeEvery) {
      glm::vec3 prev = centre + f.x * radius;
      for(int i = 1; i <= segments; ++i) {
        const float     a    = float(i) / float(segments) * 2.0f * std::numbers::pi_v<float>;
        const glm::vec3 next = centre + (f.x * std::cos(a) + f.y * std::sin(a)) * radius;
        line(prev, next);
        if(spokeEvery > 0 && i % spokeEvery == 0)
          line(f.at, next);
        prev = next;
      }
    };
    switch(marker.kind) {
      case Marker::Kind::Camera: {
        // its picture's shape: the frame's, its height the film's share of a wider frame's width
        const float                    aspect = std::max(marker.aspect, std::numeric_limits<float>::min());
        const float                    film   = kFilmMm / std::max(aspect, 1.0f);
        const float                    h      = film * 0.5f / std::max(marker.focalLengthMm, Lens::kMinFocalLengthMm);
        const float                    d      = kFrustumDepth * scale;
        const glm::vec3                centre = f.at - f.z * d;
        const glm::vec3                u = f.y * (h * d), r = f.x * (h * d * aspect);
        const std::array<glm::vec3, 4> corners = {centre - r - u, centre + r - u, centre + r + u, centre - r + u};
        for(size_t i = 0; i < corners.size(); ++i) {
          line(f.at, corners[i]);
          line(corners[i], corners[(i + 1) % corners.size()]);
        }
        // which way is up
        const glm::vec3 top = centre + u * kUpTipHeight;
        const glm::vec3 left = centre - r * kUpBaseHalf + u * kUpBaseHeight, right = centre + r * kUpBaseHalf + u * kUpBaseHeight;
        line(left, top);
        line(top, right);
        line(right, left);
        break;
      }
      case Marker::Kind::PointLight: {
        const float k = kStarArm * scale;
        line(f.at - f.x * k, f.at + f.x * k);
        line(f.at - f.y * k, f.at + f.y * k);
        line(f.at - f.z * k, f.at + f.z * k);
        for(const glm::vec3& v : {f.x + f.y + f.z, f.x - f.y + f.z, -f.x + f.y + f.z, -f.x - f.y + f.z})
          line(f.at - glm::normalize(v) * (k * kStarDiagonal), f.at + glm::normalize(v) * (k * kStarDiagonal));
        break;
      }
      case Marker::Kind::SpotLight: {
        const float length = kBeamLength * scale;
        const float radius = length * std::tan(std::clamp(marker.cone, kNarrowestCone, kWidestCone));
        ring(f.at - f.z * length, radius, kConeSegments, kConeSpokeEvery);
        break;
      }
      case Marker::Kind::DirectionalLight: {
        const float     length = kBeamLength * scale, head = kArrowHead * scale;
        const glm::vec3 dir = -f.z, tip = f.at + dir * length;
        line(f.at, tip);
        for(const glm::vec3& side : {f.x, -f.x, f.y, -f.y})
          line(tip, tip - dir * head + side * (head * kArrowHeadWidth));
        ring(f.at, head, kRingSegments, 0);
        break;
      }
    }
  }
  return out;
}

std::optional<uint32_t> markerAt(std::span<const Marker> markers, const RayFrame& ray, glm::vec2 size, glm::vec2 at, float reach) {
  std::optional<uint32_t> best;
  float                   nearest = reach;
  for(const Marker& marker : markers) {
    const auto anchor = projectToPicture(ray, size, glm::vec3(marker.toWorld[3]));
    if(!anchor)
      continue;
    if(const float d = glm::distance(*anchor, at); d < nearest) {
      nearest = d;
      best    = marker.prop;
    }
  }
  return best;
}

}  // namespace fv::scene
