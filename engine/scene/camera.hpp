#pragma once

#include "engine/scene/math.hpp"

#include <glm/glm.hpp>

#include <cstdint>

namespace fv::scene {

/// The eye's frame for tracing rays: a pixel's ray leaves `eye` along
/// forward + x * right + y * up, with x and y running -1 to 1 across the image (y down the image).
/// `right` and `up` are scaled by the field of view and the aspect, so no matrix is needed.
struct RayFrame {
  glm::vec3 eye{0.0f};
  glm::vec3 forward{0.0f, 0.0f, -1.0f};
  glm::vec3 right{1.0f, 0.0f, 0.0f};
  glm::vec3 up{0.0f, 1.0f, 0.0f};
};

/// A camera's lens, as Figure Viewer has one (the renderer's fovForFrame): a 35 mm camera's, its film
/// spanning the picture's long side.
struct Lens {
  static constexpr float kFilmMm               = 35.0f;  ///< what spans the picture's long side, mm
  static constexpr float kMinFocalLengthMm     = 1.0f;   ///< shorter is taken as this (the renderer's floor)
  static constexpr float kDefaultFocalLengthMm = 40.0f;  ///< the app's default lens

  float focalLengthMm = kDefaultFocalLengthMm;  ///< as a 35 mm camera's, mm

  /// The tangents of half the horizontal and vertical fields of a picture of `aspect` (width over
  /// height)
  glm::vec2 tanHalf(float aspect) const;
};

/// The frame a view is composed for, drawn as a guide over it (the app's src/lib/frame.ts): a setting
/// of the view, where the lens is the camera's. Without a frame the picture is the whole view; with
/// one, the view's field widens to hold the frame and a margin.
struct Framing {
  /// How far the frame lies from the view's edges, as a share of the frame where it is tightest (the
  /// app's FRAME_MARGIN)
  static constexpr float kMargin = 0.12f;

  float aspect = 0.0f;  ///< the frame's width over height; 0: no frame

  /// The tangents of half the view's horizontal and vertical fields through `lens`, for a view of
  /// `viewAspect` (width over height)
  glm::vec2 viewTanHalf(const Lens& lens, float viewAspect) const;
  /// The same for the picture: the frame's, or the view's without one
  glm::vec2 pictureTanHalf(const Lens& lens, float viewAspect) const;
  /// Where the frame lies in a view of `viewAspect`: x, y, width and height as fractions of the view's
  /// (y down), the same through any lens. The whole view without a frame.
  glm::vec4 rect(float viewAspect) const;
};

/// Where a saved view stands: the eye, the point it looks at, and its lens.
struct CameraView {
  glm::vec3 eye{0.0f, 0.0f, 5.0f};
  glm::vec3 target{0.0f};
  Lens      lens;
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
  void        setLens(const Lens& lens) { m_lens = lens; }
  const Lens& lens() const { return m_lens; }
  /// Composes the view for `framing` from the next ray frame on
  void           setFraming(const Framing& framing) { m_framing = framing; }
  const Framing& framing() const { return m_framing; }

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
  Framing   m_framing;
};

}  // namespace fv::scene
