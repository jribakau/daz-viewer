#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace fv::scene {

/// A colour given as 8-bit sRGB in 0xrrggbb (a file's "#rrggbb"), linear (IEC 61966-2-1's decoding,
/// as the app's linearColor)
glm::vec3 linearFromSrgb(uint32_t rgb);

/// The app's built-in studio image's size (studioImage): its width and height in pixels
inline constexpr uint32_t kStudioWidth  = 512;
inline constexpr uint32_t kStudioHeight = 256;

/// What surrounds the scene, as a scene file's `lighting` block gives it (the app's Env).
struct Environment {
  /// The app's built-in studio image, one colour all round, or nothing (black)
  enum class Source { Studio, Plain, None };
  /// What is seen where nothing is hit: the environment, the environment blurred, or a colour
  enum class Background { Environment, Blurred, Color };

  // the app's defaults (options.ts, defaultLighting)
  static constexpr float    kDefaultBlur            = 0.35f;     ///< a soft room behind the figure
  static constexpr uint32_t kDefaultPlainColor      = 0x808080;  ///< mid grey
  static constexpr uint32_t kDefaultBackgroundColor = 0x2a2d33;  ///< the UI's dark slate

  Source     source          = Source::Studio;
  float      intensity       = 1.0f;                                ///< the environment's light's multiplier
  float      rotationDeg     = 0.0f;                                ///< about +Y
  glm::vec3  plainColor      = linearFromSrgb(kDefaultPlainColor);  ///< Source::Plain's colour
  Background background      = Background::Blurred;
  float      blur            = kDefaultBlur;                             ///< Background::Blurred's blurriness, 0 to 1
  glm::vec3  backgroundColor = linearFromSrgb(kDefaultBackgroundColor);  ///< Background::Color's colour
};

/// The sun, a directional light (the app's Sun, which lights every environment, the studio too).
struct Sun {
  static constexpr float kDiskDegreesPerSoftness = 0.15f;  ///< the disk's diameter for each unit of softness
  // the app's defaults (options.ts, defaultLighting): a warm key from the front right, high
  static constexpr float    kDefaultIntensity    = 2.2f;
  static constexpr float    kDefaultAzimuthDeg   = 35.0f;
  static constexpr float    kDefaultElevationDeg = 50.0f;
  static constexpr uint32_t kDefaultColor        = 0xfff4e6;  ///< a warm white
  /// A 20 degree disk, a softbox at arm's length
  static constexpr float kDefaultSoftness = 20.0f / kDiskDegreesPerSoftness;

  bool      on           = true;
  float     intensity    = kDefaultIntensity;     ///< the app's strength
  float     azimuthDeg   = kDefaultAzimuthDeg;    ///< from +Z toward +X
  float     elevationDeg = kDefaultElevationDeg;  ///< above the horizon
  glm::vec3 color        = linearFromSrgb(kDefaultColor);
  float     softness     = kDefaultSoftness;  ///< the disk is kDiskDegreesPerSoftness of a degree across a unit

  /// Toward the sun, unit length (the app's sunDirection)
  glm::vec3 direction() const;
};

/// The ground under the scene (the app's Ground): an endless plane at the scene's lowest point,
/// fading out over a disk about its centre.
struct Ground {
  enum class Mode { Floor, Water, Catcher, Off };

  // the old renderer's floor (fv_lighting.cpp)
  static constexpr uint32_t kDefaultColor     = 0x7c7c7c;  ///< 20% grey linear: average ground (CIE's 0.2)
  static constexpr float    kDefaultRoughness = 0.9f;      ///< a matte studio floor
  static constexpr float    kDefaultFade      = 3.0f;      ///< wide enough that the figure stands well inside it

  Mode      mode      = Mode::Floor;
  glm::vec3 color     = linearFromSrgb(kDefaultColor);
  float     roughness = kDefaultRoughness;
  float     fade      = kDefaultFade;  ///< the disk's radius in scene radii (half the bounds' diagonal); 0: no fade
};

/// The light a scene stands in.
struct Lighting {
  Environment environment;
  Sun         sun;
  Ground      ground;
};

/// The renderer's blur amount (0 to 1 of the image's mip levels) for the app's blurriness and an
/// environment image of `width` x `height` (the app's hdrBlur)
float environmentBlur(float blurriness, uint32_t width, uint32_t height);

/// The app's built-in studio (studioImage, the three.js app's createStudioEnvironment): grey walls
/// lighter toward the ceiling, a darker floor, an overhead softbox and two panels, as a lat-long image
/// of RGBA rows from the top, read as nvpro_core2's getSphericalUv reads one.
std::vector<glm::vec4> studioImage(uint32_t width = kStudioWidth, uint32_t height = kStudioHeight);

}  // namespace fv::scene
