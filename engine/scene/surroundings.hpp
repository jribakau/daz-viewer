#pragma once

#include "engine/scene/color.hpp"
#include "engine/scene/light_mix.hpp"
#include "engine/scene/sky.hpp"
#include "engine/scene/weather.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <vector>

namespace fv::scene {

/// A lat-long image of the light round a place (an HDR file's), linear RGBA rows from the top, its
/// alpha unused: what an environment of Source::Image lights the scene with
struct EnvironmentImage {
  uint32_t               width  = 0;
  uint32_t               height = 0;
  std::vector<glm::vec4> pixels;
};

/// What surrounds the scene, as a scene file's `lighting` block gives it (the app's Env).
struct Environment {
  /// The app's built-in studio image (render::studioImage), one colour all round, nothing (black), an
  /// image loaded from a file (`image`), or the physical sky (Surroundings::sky: an atmosphere lit by
  /// the sun, its moon, night and clouds)
  enum class Source { Studio, Plain, None, Image, Sky };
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
  /// Source::Image's file, kept while another source lights the scene; empty before one is loaded
  std::filesystem::path image;

  bool operator==(const Environment&) const = default;
};

/// The sun, a directional light (the app's Sun, which lights every environment, the studio too): a
/// disk of light whose irradiance, facing it, is its intensity times its colour (the old renderer's
/// KHR_lights_punctual directional light, its size the disk's).
struct Sun {
  static constexpr float kDiskDegreesPerSoftness = 0.15f;  ///< the disk's diameter for each unit of softness
  /// The softest sun: a 30 degree disk, a softbox at arm's length (the old renderer's limit; a scene
  /// file's softer sun isn't read)
  static constexpr float kMaxSoftness = 200.0f;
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
  float softness = kDefaultSoftness;  ///< the disk is kDiskDegreesPerSoftness of a degree across a unit, 0 to kMaxSoftness

  /// Toward the sun, unit length (the app's sunDirection)
  glm::vec3 direction() const;
  /// The disk's half angle, radians: 0 for a point (no softness), the softness taken within 0 to
  /// kMaxSoftness
  float halfAngle() const;

  bool operator==(const Sun&) const = default;
};

/// The ground under the scene (the app's Ground): an endless plane at the scene's lowest point,
/// fading out over a disk about its centre. A floor, with water on it as `wet` says; the floor under a
/// body of clear water `depth` deep, out to the horizon (Water); the shadows alone over the background,
/// as a photo composite has them (Catcher); or nothing (Off).
struct Ground {
  enum class Mode { Floor, Water, Catcher, Off };

  // the old renderer's floor (fv_lighting.cpp)
  static constexpr uint32_t kDefaultColor     = 0x7c7c7c;  ///< 20% grey linear: average ground (CIE's 0.2)
  static constexpr float    kDefaultRoughness = 0.9f;      ///< a matte studio floor
  static constexpr float    kDefaultFade      = 3.0f;      ///< wide enough that the figure stands well inside it
  // the water's, the old app's defaults (options.ts, defaultRaster)
  static constexpr float kDefaultRipples = 0.25f;
  static constexpr float kDefaultDepthM  = 0.5f;
  static constexpr float kDefaultWaves   = 0.4f;
  // the depths a scene file's water is read within, metres (the old renderer's): a film to a pool's
  static constexpr float kShallowestM = 0.01f;
  static constexpr float kDeepestM    = 10.0f;
  /// Wet's amount from which the floor has puddles (the old renderer's groundWaterAt): under it, damp alone
  static constexpr float kPuddlesFrom = 0.3f;

  Mode      mode      = Mode::Floor;
  glm::vec3 color     = linearFromSrgb(kDefaultColor);
  float     roughness = kDefaultRoughness;
  float     fade      = kDefaultFade;  ///< the disk's radius in scene radii (half the bounds' diagonal); 0: no fade
  /// The floor's water: 0 dry, damp patches first, all of it damp by half, puddles from kPuddlesFrom that
  /// join until at 1 it is under a sheet of water
  float wet = 0.0f;
  /// A breeze on the water, the floor's puddles or the body of water: 0 still, a mirror, to 1
  float ripples = kDefaultRipples;
  float depthM  = kDefaultDepthM;  ///< how deep the water stands over the floor (Mode::Water)
  float waves   = kDefaultWaves;   ///< the water's swell: 0 still to 1 gentle (Mode::Water)

  bool operator==(const Ground&) const = default;
};

/// What a scene stands in: the environment round it, the sun, and the ground under it, and how the
/// light mix balances them and the scene's own lights; and the weather in its air, the haze and the rain.
/// A scene file's `lighting` block gives the environment, the sun, the physical sky, the mix, the haze and
/// the rain, its `raster.ground` the ground.
struct Surroundings {
  Environment environment;
  Sun         sun;
  Ground      ground;
  LightMix    mix;
  /// The physical sky's (Environment::Source::Sky's): what it is made of beside the sun
  Sky  sky;
  Haze haze;
  Rain rain;

  bool operator==(const Surroundings&) const = default;
};

}  // namespace fv::scene
