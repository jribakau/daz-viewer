#include "engine/scene/camera.hpp"

#include <algorithm>
#include <cmath>

namespace fv::scene {

namespace {
// A view's forward this close to straight up or down has no right of its own: +X stands in
constexpr float kUprightEpsilon = 1e-6f;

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

RayFrame rayFrame(const CameraView& view, const Framing& framing, uint32_t width, uint32_t height) {
  RayFrame        frame;
  const glm::vec3 toTarget = view.target - view.eye;
  frame.eye                = view.eye;
  if(glm::length(toTarget) > 0.0f)
    frame.forward = glm::normalize(toTarget);
  glm::vec3 right         = glm::cross(frame.forward, glm::vec3(0.0f, 1.0f, 0.0f));
  right                   = glm::length(right) > kUprightEpsilon ? glm::normalize(right) : glm::vec3(1.0f, 0.0f, 0.0f);
  const glm::vec3 up      = glm::cross(right, frame.forward);
  const glm::vec2 tanHalf = framing.viewTanHalf(view.lens, aspectOf(width, height));
  frame.right             = right * tanHalf.x;
  frame.up                = up * tanHalf.y;
  return frame;
}

}  // namespace fv::scene
