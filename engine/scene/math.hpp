#pragma once

#include <glm/glm.hpp>

#include <limits>
#include <numbers>

namespace fv::scene {

/// Radians in a degree
inline constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;

/// An axis-aligned box; empty until a point is added.
struct Bounds {
  glm::vec3 min = glm::vec3(std::numeric_limits<float>::max());
  glm::vec3 max = glm::vec3(std::numeric_limits<float>::lowest());

  bool empty() const { return min.x > max.x; }
  void add(const glm::vec3& point) {
    min = glm::min(min, point);
    max = glm::max(max, point);
  }
  glm::vec3 center() const { return empty() ? glm::vec3(0.0f) : (min + max) * 0.5f; }
  /// Half the diagonal: a sphere about center() of this radius holds the box
  float radius() const { return empty() ? 0.0f : glm::length(max - min) * 0.5f; }
};

}  // namespace fv::scene
