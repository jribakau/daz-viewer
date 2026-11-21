#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace fv::scene {

/// Where a thing stands in what it stands in (a scene file's prop `transform`): scaled, then turned,
/// then moved. Its turn is kept twice: as a quaternion, and as the angles a panel shows and takes,
/// so a turn typed in reads back as it was typed rather than as another set of angles for the same turn.
struct Transform {
  glm::vec3 translation = glm::vec3(0.0f);  ///< metres
  glm::quat rotation    = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
  /// `rotation` as degrees about X, then Y, then Z (glm's eulerAngles; the old app's panel and its files' `e`)
  glm::vec3 eulerDeg = glm::vec3(0.0f);
  glm::vec3 scale    = glm::vec3(1.0f);

  /// Turned by `degrees` about X, then Y, then Z, kept as given
  void setEuler(const glm::vec3& degrees) {
    eulerDeg = degrees;
    rotation = glm::quat(glm::radians(degrees));
  }
  /// Turned by `turn` (a unit quaternion), its angles worked out from it
  void setRotation(const glm::quat& turn) {
    rotation = turn;
    eulerDeg = glm::degrees(glm::eulerAngles(turn));
  }
  /// From what it stands in to its own space
  glm::mat4 matrix() const {
    return glm::translate(glm::mat4(1.0f), translation) * glm::mat4_cast(rotation) * glm::scale(glm::mat4(1.0f), scale);
  }

  bool operator==(const Transform&) const = default;
};

}  // namespace fv::scene
