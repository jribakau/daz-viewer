#pragma once

#include "engine/scene/camera.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace fv::scene {

/// What a prop with nothing to draw shows as over the picture (the old renderer's line helpers): a
/// camera as its frustum, a short pyramid along its -Z with a triangle on the side that is up; a point
/// light as a star, a spot as its cone, a directional light as an arrow down its -Z over a ring. Not
/// part of the scene: no ray meets one and a saved picture hasn't it, but a click near its anchor
/// (markerAt) picks its prop. It keeps its size on the screen, however far it stands.
struct Marker {
  /// What its prop is, which says its shape: a frustum, a star, a cone, an arrow over a ring
  enum class Kind : uint8_t { Camera, PointLight, SpotLight, DirectionalLight };

  /// Its size in the world, as a share of its anchor's distance from the eye (the old renderer's)...
  static constexpr float kScreenShare = 0.06f;
  /// ...within these, metres: a marker in the eye's face or a kilometre off stays a marker
  static constexpr float kLeastSize = 0.05f;
  static constexpr float kMostSize  = 2.0f;
  /// How far from its anchor a click picks it, pixels (the old renderer's helperAt)
  static constexpr float kPickReach = 14.0f;

  Kind      kind    = Kind::Camera;
  uint32_t  prop    = 0;                ///< the document's prop it stands for (doc::Prop::id)
  glm::mat4 toWorld = glm::mat4(1.0f);  ///< where its prop stands: its anchor at the origin, looking down its -Z
  glm::vec4 color   = glm::vec4(1.0f);  ///< rgb sRGB-encoded, as the picture; a: how opaque it is drawn
  /// A camera's: its lens's focal length, mm (scene::Lens's), and the shape of the frame it is drawn
  /// as, width over height
  float focalLengthMm = Lens::kDefaultFocalLengthMm;
  float aspect        = 1.0f;
  float cone          = 0.0f;  ///< a spot's: its outer cone, radians from its axis

  bool operator==(const Marker&) const = default;
};

/// A line of a marker across a picture, in its pixels from its top left corner
struct MarkerLine {
  glm::vec2 from   = glm::vec2(0.0f);
  glm::vec2 to     = glm::vec2(0.0f);
  uint32_t  marker = 0;  ///< which of the markers laid out it is of
};

/// The size `marker` is drawn at in the world seen from `eye`, metres
float markerSize(const Marker& marker, const glm::vec3& eye);
/// `markers` as lines across a picture of `size` pixels seen through `ray`, each marker's lines
/// together and in their order: a line with an end behind the eye cut where it passes the eye's plane,
/// one wholly behind it left out
std::vector<MarkerLine> markerLines(std::span<const Marker> markers, const RayFrame& ray, glm::vec2 size);
/// The prop of the marker whose anchor is nearest `at` (pixels) in a picture of `size` seen through
/// `ray`, within `reach` pixels; none
std::optional<uint32_t> markerAt(std::span<const Marker> markers, const RayFrame& ray, glm::vec2 size, glm::vec2 at, float reach);

}  // namespace fv::scene
