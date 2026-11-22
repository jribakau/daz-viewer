#include "engine/session/orbit_camera.hpp"

#include <algorithm>
#include <cmath>

namespace fv::session {

namespace {
constexpr float kFitPitch         = 15.0f * scene::kDegree;  // a fitted view looks down this much
constexpr float kMinDistanceShare = 1e-4f;                   // the closest dolly, as a share of the distance placed at
constexpr float kMinFitRadius     = 1e-3f;                   // a smaller scene is fitted as if it were this big
}  // namespace

void OrbitCamera::fit(const scene::Bounds& bounds, const scene::Framing& framing, float viewAspect) {
  const glm::vec2 tanHalf = framing.pictureTanHalf(m_lens, viewAspect);
  const float     radius  = std::max(bounds.radius(), kMinFitRadius);
  m_target                = bounds.center();
  m_distance              = kFitMargin * radius / std::sin(std::atan(std::min(tanHalf.x, tanHalf.y)));
  m_minDistance           = m_distance * kMinDistanceShare;
  m_yaw                   = 0.0f;
  m_pitch                 = kFitPitch;
}

void OrbitCamera::setView(const scene::CameraView& view) {
  m_lens                   = view.lens;
  m_rollDeg                = view.rollDeg;
  const glm::vec3 back     = view.eye - view.target;
  const float     distance = glm::length(back);
  m_target                 = view.target;
  if(!(distance > 0.0f))
    return;  // no direction to look along: keep the one there is
  m_distance    = distance;
  m_minDistance = distance * kMinDistanceShare;
  m_yaw         = std::atan2(back.x, back.z);  // eye() puts the eye at (sin yaw, ., cos yaw) about the target
  m_pitch       = std::clamp(std::asin(std::clamp(back.y / distance, -1.0f, 1.0f)), -kMaxPitch, kMaxPitch);
}

void OrbitCamera::orbit(float dx, float dy) {
  m_yaw   = std::remainder(m_yaw - dx * kOrbitPerPixel, 360.0f * scene::kDegree);
  m_pitch = std::clamp(m_pitch + dy * kOrbitPerPixel, -kMaxPitch, kMaxPitch);
}

void OrbitCamera::pan(float dx, float dy, float viewWidth, float viewHeight, const scene::Framing& framing) {
  // a pixel at the target's distance is this many world units, so the point under the pointer follows it
  const float           height   = std::max(viewHeight, 1.0f);
  const float           tanHalfY = framing.viewTanHalf(m_lens, std::max(viewWidth, 1.0f) / height).y;
  const float           perPixel = 2.0f * m_distance * tanHalfY / height;
  const scene::RayFrame frame    = scene::rayFrame(view(), {}, 1, 1);
  const glm::vec3       across   = -dx * glm::normalize(frame.right) + dy * glm::normalize(frame.up);
  m_target += across * perPixel;
}

void OrbitCamera::dolly(float steps) {
  m_distance = std::max(m_distance * std::pow(kDollyPerStep, steps), m_minDistance);
}

glm::vec3 OrbitCamera::eye() const {
  const glm::vec3 back(std::sin(m_yaw) * std::cos(m_pitch), std::sin(m_pitch), std::cos(m_yaw) * std::cos(m_pitch));
  return m_target + back * m_distance;
}

}  // namespace fv::session
