#include "engine/scene/camera.hpp"

#include <algorithm>
#include <cmath>

namespace fv::scene {

namespace {
// A view's forward this close to straight up or down has no right of its own: +X stands in
constexpr float kUprightEpsilon = 1e-6f;
// A camera's lean under this, radians, is a saved float's noise, not a roll: it is read as level
constexpr float kLevelRoll = 1e-5f;

float aspectOf(uint32_t width, uint32_t height) {
  return float(std::max(width, 1u)) / float(std::max(height, 1u));
}

// A view along `forward`'s right and up as it stands upright, unit length
struct Upright {
  glm::vec3 right;
  glm::vec3 up;
};
Upright uprightOf(const glm::vec3& forward) {
  glm::vec3 right = glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f));
  right           = glm::length(right) > kUprightEpsilon ? glm::normalize(right) : glm::vec3(1.0f, 0.0f, 0.0f);
  return {.right = right, .up = glm::cross(right, forward)};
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

RayFrame rayFrame(const CameraView& view, const Framing& framing, uint32_t width, uint32_t height) {
  const glm::mat4 world   = cameraToWorld(view);
  const glm::vec2 tanHalf = framing.viewTanHalf(view.lens, aspectOf(width, height));
  return {.eye     = view.eye,
          .forward = -glm::vec3(world[2]),
          .right   = glm::vec3(world[0]) * tanHalf.x,
          .up      = glm::vec3(world[1]) * tanHalf.y};
}

glm::mat4 cameraToWorld(const CameraView& view) {
  const glm::vec3 toTarget = view.target - view.eye;
  const glm::vec3 forward  = glm::length(toTarget) > 0.0f ? glm::normalize(toTarget) : glm::vec3(0.0f, 0.0f, -1.0f);
  const Upright   upright  = uprightOf(forward);
  // the roll turns the right toward the up
  const float     roll  = glm::radians(view.rollDeg);
  const glm::vec3 right = std::cos(roll) * upright.right + std::sin(roll) * upright.up;
  const glm::vec3 up    = std::cos(roll) * upright.up - std::sin(roll) * upright.right;
  glm::mat4       world(1.0f);
  world[0] = glm::vec4(right, 0.0f);
  world[1] = glm::vec4(up, 0.0f);
  world[2] = glm::vec4(-forward, 0.0f);
  world[3] = glm::vec4(view.eye, 1.0f);
  return world;
}

CameraView viewThrough(const glm::mat4& world, float targetDistance, const Lens& lens) {
  const glm::vec3 eye(world[3]);
  const glm::vec3 back(world[2]);
  const glm::vec3 forward = glm::length(back) > 0.0f ? -glm::normalize(back) : glm::vec3(0.0f, 0.0f, -1.0f);
  CameraView      view{.eye = eye, .target = eye + forward * targetDistance, .lens = lens};
  // its up's turn from upright about the line of sight (cameraToWorld's the other way)
  const Upright   upright = uprightOf(forward);
  const glm::vec3 up      = glm::vec3(world[1]) - forward * glm::dot(glm::vec3(world[1]), forward);
  if(glm::length(up) > kUprightEpsilon) {
    const float roll = std::atan2(-glm::dot(up, upright.right), glm::dot(up, upright.up));
    if(std::abs(roll) > kLevelRoll)
      view.rollDeg = glm::degrees(roll);
  }
  return view;
}

}  // namespace fv::scene
