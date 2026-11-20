#include "engine/scene/camera.hpp"

#include <algorithm>
#include <cmath>

namespace fv::scene {

namespace {
constexpr float kFitPitch         = 15.0f * kDegree;  // a fitted view looks down this much
constexpr float kMinDistanceShare = 1e-4f;            // the closest dolly, as a share of the fitted distance
}  // namespace

void OrbitCamera::fit(const Bounds& bounds) {
  m_target           = bounds.center();
  const float radius = std::max(bounds.radius(), 1e-3f);
  m_distance         = kFitMargin * radius / std::sin(m_fovY * 0.5f);
  m_minDistance      = m_distance * kMinDistanceShare;
  m_yaw              = 0.0f;
  m_pitch            = kFitPitch;
}

void OrbitCamera::orbit(float dx, float dy) {
  m_yaw   = std::remainder(m_yaw - dx * kOrbitPerPixel, 360.0f * kDegree);
  m_pitch = std::clamp(m_pitch + dy * kOrbitPerPixel, -kMaxPitch, kMaxPitch);
}

void OrbitCamera::pan(float dx, float dy, float viewHeight) {
  // a pixel at the target's distance is this many world units, so the point under the pointer follows it
  const float    perPixel = 2.0f * m_distance * std::tan(m_fovY * 0.5f) / std::max(viewHeight, 1.0f);
  const RayFrame frame    = rayFrame(1, 1);
  m_target += (-dx * glm::normalize(frame.right) + dy * glm::normalize(frame.up)) * perPixel;
}

void OrbitCamera::dolly(float steps) {
  m_distance = std::max(m_distance * std::pow(kDollyPerStep, steps), m_minDistance);
}

glm::vec3 OrbitCamera::eye() const {
  const glm::vec3 back(std::sin(m_yaw) * std::cos(m_pitch), std::sin(m_pitch), std::cos(m_yaw) * std::cos(m_pitch));
  return m_target + back * m_distance;
}

RayFrame OrbitCamera::rayFrame(uint32_t width, uint32_t height) const {
  RayFrame frame;
  frame.eye               = eye();
  frame.forward           = glm::normalize(m_target - frame.eye);
  const glm::vec3 right   = glm::normalize(glm::cross(frame.forward, glm::vec3(0.0f, 1.0f, 0.0f)));
  const glm::vec3 up      = glm::cross(right, frame.forward);
  const float     tanHalf = std::tan(m_fovY * 0.5f);
  const float     aspect  = float(std::max(width, 1u)) / float(std::max(height, 1u));
  frame.right             = right * tanHalf * aspect;
  frame.up                = up * tanHalf;
  return frame;
}

}  // namespace fv::scene
