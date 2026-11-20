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

/// A lens and the frame the view is composed for, as Figure Viewer frames a picture (the renderer's
/// fovForFrame, the app's src/lib/frame.ts): the lens's 35 mm of film spans the picture's long side.
/// Without a frame the picture is the whole view. With one, the view's field widens to hold the frame
/// and a margin, and the frame is drawn as a guide over the rest.
struct Lens {
  static constexpr float kFilmMm               = 35.0f;  ///< what spans the picture's long side, mm
  static constexpr float kMinFocalLengthMm     = 1.0f;   ///< shorter is taken as this (the renderer's floor)
  static constexpr float kDefaultFocalLengthMm = 40.0f;  ///< the app's default lens
  /// How far a frame guide leaves the frame from the view's edges, as a share of the frame where it
  /// is tightest (the app's FRAME_MARGIN)
  static constexpr float kFrameMargin = 0.12f;

  float focalLengthMm = kDefaultFocalLengthMm;  ///< the lens's, mm, as a 35 mm camera's
  float frameAspect   = 0.0f;                   ///< the frame's width over height; 0: no frame

  /// The tangents of half the view's horizontal and vertical fields, for a view of `viewAspect`
  /// (width over height)
  glm::vec2 viewTanHalf(float viewAspect) const;
  /// The same for the picture: the frame's, or the view's without one
  glm::vec2 pictureTanHalf(float viewAspect) const;
  /// Where the frame lies in the view: x, y, width and height as fractions of the view's (y down).
  /// The whole view without a frame.
  glm::vec4 frameRect(float viewAspect) const;
};

/// Where a saved view stands: the eye, the point it looks at, and its lens.
struct CameraView {
  glm::vec3 eye{0.0f, 0.0f, 5.0f};
  glm::vec3 target{0.0f};
  float     focalLengthMm = Lens::kDefaultFocalLengthMm;
};

/// A camera that turns about a point: left drag orbits, middle drag pans, the wheel dollies.
/// Y is up, as in glTF. Placeholder controls until FV's own are ported.
class OrbitCamera {
public:
  static constexpr float kMaxPitch      = 89.0f * kDegree;  // short of the pole, where yaw is undefined
  static constexpr float kOrbitPerPixel = 0.3f * kDegree;
  static constexpr float kDollyPerStep  = 0.85f;  // the distance's factor for one wheel notch in
  static constexpr float kFitMargin     = 1.1f;   // a fitted scene's sphere fills this much less than the picture

  /// Looks at `bounds` from the front and a little above, far enough that it fits the picture of a
  /// view of `viewAspect` (width over height).
  void fit(const Bounds& bounds, float viewAspect);
  /// Looks from `eye` at `target`, upright (pitch short of the poles).
  void lookAt(const glm::vec3& eye, const glm::vec3& target);
  /// Turns about the target by a drag of `dx`, `dy` pixels.
  void orbit(float dx, float dy);
  /// Moves the target and the eye together, a drag of `dx`, `dy` pixels in a view `viewWidth` x
  /// `viewHeight`.
  void pan(float dx, float dy, float viewWidth, float viewHeight);
  /// Moves toward the target (`steps` > 0) or away, never through it.
  void dolly(float steps);

  /// Takes `lens` from the next ray frame on; the eye and the target stay where they are
  void setLens(const Lens& lens) { m_lens = lens; }
  /// The lens, and the frame the view is composed for
  const Lens& lens() const { return m_lens; }

  glm::vec3 eye() const;
  glm::vec3 target() const { return m_target; }
  float     distance() const { return m_distance; }
  float     pitch() const { return m_pitch; }
  float     yaw() const { return m_yaw; }
  /// The frame a renderer traces through, for an image `width` x `height`
  RayFrame rayFrame(uint32_t width, uint32_t height) const;

private:
  glm::vec3 m_target{0.0f};
  float     m_distance    = 5.0f;
  float     m_yaw         = 0.0f;  // about +Y; 0 looks down -Z
  float     m_pitch       = 0.0f;  // up from the horizon
  float     m_minDistance = 1e-3f;
  Lens      m_lens;
};

}  // namespace fv::scene
