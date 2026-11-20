#include "engine/scene/camera.hpp"

#include <algorithm>
#include <cmath>

namespace fv::scene {

namespace {
constexpr float kFitPitch         = 15.0f * kDegree;  // a fitted view looks down this much
constexpr float kMinDistanceShare = 1e-4f;            // the closest dolly, as a share of the distance placed at

float aspectOf(uint32_t width, uint32_t height) {
  return float(std::max(width, 1u)) / float(std::max(height, 1u));
}
}  // namespace

glm::vec2 Lens::tanHalf(float aspect) const {
  // the long side spans the film
  const float longSide = kFilmMm * 0.5f / std::max(focalLengthMm, kMinFocalLengthMm);
  return aspect >= 1.0f ? glm::vec2(longSide, longSide / aspect) : glm::vec2(longSide * aspect, longSide);
}

glm::vec2 Framing::viewTanHalf(const Lens& lens, float viewAspect) const {
  if(!(aspect > 0.0f) || !(viewAspect > 0.0f))
    return lens.tanHalf(viewAspect > 0.0f ? viewAspect : 1.0f);
  // as wide as the frame needs, whichever of its sides is the tighter fit, and the margin
  const glm::vec2 frame = lens.tanHalf(aspect);
  const float     y     = std::max(frame.y, frame.x / viewAspect) * (1.0f + kMargin);
  return {y * viewAspect, y};
}

glm::vec2 Framing::pictureTanHalf(const Lens& lens, float viewAspect) const {
  return aspect > 0.0f ? lens.tanHalf(aspect) : viewTanHalf(lens, viewAspect);
}

glm::vec4 Framing::rect(float viewAspect) const {
  if(!(aspect > 0.0f) || !(viewAspect > 0.0f))
    return {0.0f, 0.0f, 1.0f, 1.0f};
  // both fields scale with the focal length, so their ratio is any lens's
  const Lens      any;
  const glm::vec2 size = pictureTanHalf(any, viewAspect) / viewTanHalf(any, viewAspect);
  return {(1.0f - size.x) * 0.5f, (1.0f - size.y) * 0.5f, size.x, size.y};
}

void OrbitCamera::fit(const Bounds& bounds, float viewAspect) {
  const glm::vec2 tanHalf = m_framing.pictureTanHalf(m_lens, viewAspect);
  const float     radius  = std::max(bounds.radius(), 1e-3f);
  m_target                = bounds.center();
  m_distance              = kFitMargin * radius / std::sin(std::atan(std::min(tanHalf.x, tanHalf.y)));
  m_minDistance           = m_distance * kMinDistanceShare;
  m_yaw                   = 0.0f;
  m_pitch                 = kFitPitch;
}

void OrbitCamera::lookAt(const glm::vec3& eye, const glm::vec3& target) {
  const glm::vec3 back     = eye - target;
  const float     distance = glm::length(back);
  m_target                 = target;
  if(!(distance > 0.0f))
    return;  // no direction to look along: keep the one there is
  m_distance    = distance;
  m_minDistance = distance * kMinDistanceShare;
  m_yaw         = std::atan2(back.x, back.z);  // eye() puts the eye at (sin yaw, ., cos yaw) about the target
  m_pitch       = std::clamp(std::asin(std::clamp(back.y / distance, -1.0f, 1.0f)), -kMaxPitch, kMaxPitch);
}

void OrbitCamera::orbit(float dx, float dy) {
  m_yaw   = std::remainder(m_yaw - dx * kOrbitPerPixel, 360.0f * kDegree);
  m_pitch = std::clamp(m_pitch + dy * kOrbitPerPixel, -kMaxPitch, kMaxPitch);
}

void OrbitCamera::pan(float dx, float dy, float viewWidth, float viewHeight) {
  // a pixel at the target's distance is this many world units, so the point under the pointer follows it
  const float     height   = std::max(viewHeight, 1.0f);
  const float     tanHalfY = m_framing.viewTanHalf(m_lens, std::max(viewWidth, 1.0f) / height).y;
  const float     perPixel = 2.0f * m_distance * tanHalfY / height;
  const RayFrame  frame    = rayFrame(1, 1);
  const glm::vec3 across   = -dx * glm::normalize(frame.right) + dy * glm::normalize(frame.up);
  m_target += across * perPixel;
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
  const glm::vec2 tanHalf = m_framing.viewTanHalf(m_lens, aspectOf(width, height));
  frame.right             = right * tanHalf.x;
  frame.up                = up * tanHalf.y;
  return frame;
}

}  // namespace fv::scene
