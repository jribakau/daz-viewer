#include "engine/scene/surroundings.hpp"

#include "engine/scene/math.hpp"

#include <algorithm>
#include <cmath>

namespace fv::scene {

glm::vec3 Sun::direction() const {
  const float az = azimuthDeg * kDegree, el = elevationDeg * kDegree;
  return {std::cos(el) * std::sin(az), std::sin(el), std::cos(el) * std::cos(az)};
}

float Sun::halfAngle() const {
  return 0.5f * kDiskDegreesPerSoftness * std::clamp(softness, 0.0f, kMaxSoftness) * kDegree;
}

}  // namespace fv::scene
