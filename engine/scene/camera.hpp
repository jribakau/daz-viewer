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
/// spanning the picture's long side, and with depth of field a thin lens of its aperture, focused on a
/// plane across the view (the old renderer's).
struct Lens {
  /// Where depth of field focuses: on the orbit target, which follows the view, or a fixed distance
  enum class Focus { Target, Distance };

  static constexpr float kFilmMm               = 35.0f;  ///< what spans the picture's long side, mm
  static constexpr float kMinFocalLengthMm     = 1.0f;   ///< shorter is taken as this (the renderer's floor)
  static constexpr float kDefaultFocalLengthMm = 40.0f;  ///< the app's default lens
  static constexpr float kDefaultFStop         = 2.8f;   ///< the app's: a fast lens wide open
  static constexpr float kDefaultFocusM        = 3.0f;   ///< the app's fixed focus: a figure across a room
  static constexpr float kNearestFocusM        = 0.05f;  ///< a macro lens's nearest; nearer is taken as this
  static constexpr int   kMostBlades           = 16;     ///< the old renderer's; more reads as round
  static constexpr float kMmPerMetre           = 1000.0f;

  float focalLengthMm    = kDefaultFocalLengthMm;  ///< as a 35 mm camera's, mm
  bool  depthOfField     = false;                  ///< out of focus in front of the focus and behind it
  float fStop            = kDefaultFStop;          ///< the aperture: the focal length over its diameter
  Focus focus            = Focus::Target;
  float focusDistanceM   = kDefaultFocusM;  ///< Focus::Distance's, along the view, in metres (the scene's units)
  int   blades           = 0;               ///< the aperture's straight blades: under 3 a round one
  float bladeRotationDeg = 0.0f;            ///< a corner's angle from the camera's right toward its up

  /// The tangents of half the horizontal and vertical fields of a picture of `aspect` (width over
  /// height)
  glm::vec2 tanHalf(float aspect) const;
  /// The aperture's radius, metres: half the focal length over the f-number; 0 without depth of field
  float apertureRadiusM() const {
    return depthOfField && fStop > 0.0f ? focalLengthMm / (2.0f * fStop) / kMmPerMetre : 0.0f;
  }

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

/// How far ahead of a camera the point its view orbits is when nothing says, metres: a figure across a
/// room (the old app's camera prop's)
inline constexpr float kDefaultTargetDistance = 3.0f;

/// Where a saved view stands: the eye, the point it looks at, its lens, and how it leans.
struct CameraView {
  glm::vec3 eye{0.0f, 0.0f, 5.0f};
  glm::vec3 target{0.0f};
  Lens      lens;
  /// Its turn about the line of sight from upright, degrees: + turns its right up (a Dutch angle), as a
  /// camera prop's rotation about its own Z
  float rollDeg = 0.0f;

  bool operator==(const CameraView&) const = default;
};

/// The frame a renderer traces through for `view`, composed for `framing`, in an image `width` x
/// `height`: upright (+Y up) but for the view's roll; one looking straight up or down has +X for its
/// right before it.
RayFrame rayFrame(const CameraView& view, const Framing& framing, uint32_t width, uint32_t height);

/// Where a camera looking along `view` stands in the world, as a glTF camera does: its right, its up
/// (the view's roll in both) and its back (+Z, away from the target) unit, its eye the origin
glm::mat4 cameraToWorld(const CameraView& view);

/// The view through a camera standing at `world` (a glTF camera's, looking down its -Z): from its eye at
/// the point `targetDistance` ahead, through `lens`, leaning as its up leans from upright
CameraView viewThrough(const glm::mat4& world, float targetDistance, const Lens& lens);

}  // namespace fv::scene
