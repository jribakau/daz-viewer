#pragma once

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

  bool operator==(const Lens&) const = default;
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

  bool operator==(const Framing&) const = default;
};

/// Where a saved view stands: the eye, the point it looks at, and its lens.
struct CameraView {
  glm::vec3 eye{0.0f, 0.0f, 5.0f};
  glm::vec3 target{0.0f};
  Lens      lens;

  bool operator==(const CameraView&) const = default;
};

/// The frame a renderer traces through for `view`, composed for `framing`, in an image `width` x
/// `height`. The view is upright (+Y up); one looking straight up or down has +X for its right.
RayFrame rayFrame(const CameraView& view, const Framing& framing, uint32_t width, uint32_t height);

}  // namespace fv::scene
