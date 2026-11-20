#pragma once

#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

namespace fv::scene {

/// Radians in a degree
inline constexpr float kDegree = 3.14159265358979323846f / 180.0f;

/// The eye's frame for tracing rays: a pixel's ray leaves `eye` along
/// forward + x * right + y * up, with x and y running -1 to 1 across the image (y down the image).
/// `right` and `up` are scaled by the field of view and the aspect, so no matrix is needed.
struct RayFrame {
  glm::vec3 eye{0.0f};
  glm::vec3 forward{0.0f, 0.0f, -1.0f};
  glm::vec3 right{1.0f, 0.0f, 0.0f};
  glm::vec3 up{0.0f, 1.0f, 0.0f};
};

/// A camera that turns about a point: left drag orbits, middle drag pans, the wheel dollies.
/// Y is up, as in glTF. Placeholder controls until FV's own are ported.
class OrbitCamera {
public:
  static constexpr float kDefaultFovY   = 45.0f * kDegree;
  static constexpr float kMaxPitch      = 89.0f * kDegree;  // short of the pole, where yaw is undefined
  static constexpr float kOrbitPerPixel = 0.3f * kDegree;
  static constexpr float kDollyPerStep  = 0.85f;  // the distance's factor for one wheel notch in
  static constexpr float kFitMargin     = 1.1f;   // a fitted scene's sphere fills this much less than the view

  /// Looks at `bounds` from the front and a little above, far enough that it fits the view.
  void fit(const Bounds& bounds);
  /// Turns about the target by a drag of `dx`, `dy` pixels.
  void orbit(float dx, float dy);
  /// Moves the target and the eye together, a drag of `dx`, `dy` pixels in a view `viewHeight` tall.
  void pan(float dx, float dy, float viewHeight);
  /// Moves toward the target (`steps` > 0) or away, never through it.
  void dolly(float steps);

  glm::vec3 eye() const;
  glm::vec3 target() const { return m_target; }
  float     distance() const { return m_distance; }
  float     pitch() const { return m_pitch; }
  float     yaw() const { return m_yaw; }
  float     fovY() const { return m_fovY; }
  /// The frame a renderer traces through, for an image `width` x `height`
  RayFrame rayFrame(uint32_t width, uint32_t height) const;

private:
  glm::vec3 m_target{0.0f};
  float     m_distance    = 5.0f;
  float     m_yaw         = 0.0f;  // about +Y; 0 looks down -Z
  float     m_pitch       = 0.0f;  // up from the horizon
  float     m_fovY        = kDefaultFovY;
  float     m_minDistance = 1e-3f;
};

}  // namespace fv::scene
