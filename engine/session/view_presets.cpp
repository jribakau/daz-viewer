#include "engine/session/view_presets.hpp"

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>

namespace fv::session {

namespace {
// How far a top or bottom view leans toward the front, so its up stays the world's (the old renderer's)
constexpr float kPoleLean = 1e-4f;
// The three-quarter view's way to the eye: right of the front and a little above (the old renderer's)
constexpr glm::vec3 kThreeQuarter(0.35f, 0.18f, 1.0f);
// How far a view standing on its target is put from it, metres
constexpr float kDefaultDistance = 1.0f;
// Nearer than this, the eye stands on its target
constexpr float kLeastDistance = 1e-4f;
}  // namespace

glm::vec3 presetDirection(ViewPreset preset) {
  switch(preset) {
    case ViewPreset::Front:
      return {0.0f, 0.0f, 1.0f};
    case ViewPreset::Back:
      return {0.0f, 0.0f, -1.0f};
    case ViewPreset::Right:
      return {1.0f, 0.0f, 0.0f};
    case ViewPreset::Left:
      return {-1.0f, 0.0f, 0.0f};
    case ViewPreset::Top:
      return glm::normalize(glm::vec3(0.0f, 1.0f, kPoleLean));
    case ViewPreset::Bottom:
      return glm::normalize(glm::vec3(0.0f, -1.0f, kPoleLean));
    case ViewPreset::ThreeQuarter:
      return glm::normalize(kThreeQuarter);
  }
  return {0.0f, 0.0f, 1.0f};
}

scene::CameraView presetView(const scene::CameraView& view, ViewPreset preset) {
  float distance = glm::distance(view.eye, view.target);
  if(!(distance > kLeastDistance))
    distance = kDefaultDistance;
  return {.eye = view.target + presetDirection(preset) * distance, .target = view.target, .lens = view.lens};
}

std::vector<scene::CameraView> turntableViews(const scene::CameraView& view, uint32_t frames) {
  const uint32_t                 count  = std::max(frames, 1u);
  const glm::vec3                offset = view.eye - view.target;
  std::vector<scene::CameraView> out;
  out.reserve(count);
  for(uint32_t i = 0; i < count; ++i) {
    // turned about +Y: from +Z toward +X, as the old app's turn
    const float     angle = glm::two_pi<float>() * float(i) / float(count);
    const float     c = std::cos(angle), s = std::sin(angle);
    const glm::vec3 turned(offset.x * c + offset.z * s, offset.y, -offset.x * s + offset.z * c);
    out.push_back({.eye = view.target + turned, .target = view.target, .lens = view.lens});
  }
  return out;
}

}  // namespace fv::session
