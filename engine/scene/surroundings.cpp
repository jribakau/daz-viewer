#include "engine/scene/surroundings.hpp"

#include "engine/scene/math.hpp"

#include <cmath>

namespace fv::scene {

glm::vec3 Sun::direction() const {
  const float az = azimuthDeg * kDegree, el = elevationDeg * kDegree;
  return {std::cos(el) * std::sin(az), std::sin(el), std::cos(el) * std::cos(az)};
}

}  // namespace fv::scene
