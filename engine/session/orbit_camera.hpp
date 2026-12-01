#pragma once

#include "engine/scene/camera.hpp"
#include "engine/scene/math.hpp"

#include <glm/glm.hpp>

namespace fv::session {

/// The camera's placeholder controls, until FV's own are ported: a camera that turns about a point
/// (left drag orbits, middle drag pans, the wheel dollies). It keeps its turn and distance itself and
/// gives the view they make (view()), which the document holds and the renderer draws. Y is up, as in
/// glTF.
class OrbitCamera {
public:
  static constexpr float kMaxPitch      = 89.0f * scene::kDegree;  ///< short of the pole, where yaw is undefined
  static constexpr float kOrbitPerPixel = 0.3f * scene::kDegree;
  static constexpr float kDollyPerStep  = 0.85f;  ///< the distance's factor for one wheel notch in
  static constexpr float kFitMargin     = 1.1f;   ///< a fitted scene's sphere fills this much less than the picture

  /// Looks at `bounds` from the front and a little above, far enough that it fits the picture of a
  /// view of `viewAspect` (width over height) composed for `framing`.
  void fit(const scene::Bounds& bounds, const scene::Framing& framing, float viewAspect);
  /// Stands where `view` says, with its lens and its roll (pitch short of the poles)
  void setView(const scene::CameraView& view);
  /// Where it stands: its eye, its target, its lens and its roll, which its moves keep
  scene::CameraView view() const { return {.eye = eye(), .target = m_target, .lens = m_lens, .rollDeg = m_rollDeg}; }

  /// Turns about the target by a drag of `dx`, `dy` pixels.
  void orbit(float dx, float dy);
  /// Moves the target and the eye together, a drag of `dx`, `dy` pixels in a view `viewWidth` x
  /// `viewHeight` composed for `framing`, so the point under the pointer follows it.
  void pan(float dx, float dy, float viewWidth, float viewHeight, const scene::Framing& framing);
  /// Moves toward the target (`steps` > 0) or away, never through it.
  void dolly(float steps);
  /// Looks at `target` from as far and as turned as it looks now: what follows a walked figure
  void follow(const glm::vec3& target) { m_target = target; }

  glm::vec3 eye() const;
  glm::vec3 target() const { return m_target; }
  float     distance() const { return m_distance; }
  float     pitch() const { return m_pitch; }
  float     yaw() const { return m_yaw; }

private:
  glm::vec3   m_target{0.0f};
  float       m_distance    = 5.0f;
  float       m_yaw         = 0.0f;  // about +Y; 0 looks down -Z
  float       m_pitch       = 0.0f;  // up from the horizon
  float       m_minDistance = 1e-3f;
  float       m_rollDeg     = 0.0f;  // about the line of sight (scene::CameraView::rollDeg)
  scene::Lens m_lens;
};

}  // namespace fv::session
