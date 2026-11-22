#pragma once

#include "engine/scene/sun_path.hpp"

#include <glm/glm.hpp>

#include <array>

namespace fv::scene {

struct Surroundings;

/// What the physical sky lights the scene with, as the renderer draws it (the old app's fv_lighting.cpp
/// rendererParams for the sky: its moon, its night and the sun's share), from the surroundings: the sun,
/// or at night the moon once its light beats the twilight's, the other body's sky beside it, and the
/// night's glow and stars turned by the clock.
struct SkyLight {
  bool on = false;  ///< the environment is the physical sky
  /// Toward the sky's light: the sun, or the moon while it is the light (unit, the world's frame)
  glm::vec3 toLight{0.0f, 1.0f, 0.0f};
  glm::vec3 toSun{0.0f, 1.0f, 0.0f};  ///< toward the sun, whether it is the light or not
  bool      lightIsMoon = false;
  /// Everything the sky gives against the sun's light: the moon's share of it once it is the light, else 1
  float lightScale = 1.0f;
  /// The sun's light against what the atmosphere gives it: its strength over its default's, 0 when it is
  /// off; 1 by moonlight (the Sun section's strength and switch are the sun's)
  float sunScale = 1.0f;
  // the moon as it is drawn: toward it; its face's light per unit of its shading and its dark side's per
  // unit of its albedo, against the sky's light (0 and 0: none drawn)
  glm::vec3 toMoon{0.0f, -1.0f, 0.0f};
  float     moonScale      = 0.0f;
  float     moonEarthshine = 0.0f;
  /// The other body's sky beside the light's: the moon's at twilight, the sun's twilight once the moon is
  /// the light; toward it, and its light against the sky's (0 none)
  glm::vec3 toSecond{0.0f, -1.0f, 0.0f};
  float     secondScale = 0.0f;
  /// The night's glow, Milky Way and stars against the sky's light, 0 none (by day, or the night sky off)
  float nightScale = 0.0f;
  /// Where the celestial (J2000 equatorial) axes point in the world by the clock: right ascension 0 and
  /// 90 on the equator, and the north pole
  std::array<glm::vec3, 3> celestial{glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1)};

  bool operator==(const SkyLight&) const = default;
};

/// The physical sky's light for `surroundings` (SkyLight); `on` false for any other environment
SkyLight skyLightOf(const Surroundings& surroundings, double latitudeDeg = kLatitudeDeg);

/// Where the celestial axes point in the world for a night's clock (SkyLight::celestial): a direction's
/// hour angle from the sidereal time, its height and its swing from the meridian's south, turned by `turn`
std::array<glm::vec3, 3> celestialAxes(const SkyTurn& clock, double latitudeDeg = kLatitudeDeg);

/// What the physical sky's clouds leave of its light, as a bake measured it: `sky`, the sky's own light on a
/// figure with the clouds against without them; `sun`, the share of the sun that gets past them. 1 and 1
/// under a clear sky.
struct CloudReading {
  float sky                                   = 1.0f;
  float sun                                   = 1.0f;
  bool  operator==(const CloudReading&) const = default;
};
/// The light the clouds leave a figure against a clear sky's at the same sun: the sky's share of a clear
/// day's (skyShare) as the clouds leave it, and the sun's as much as gets through (the old renderer's
/// cloudLight); 1 for any other environment
double cloudLight(const Surroundings& surroundings, const CloudReading& reading, double latitudeDeg = kLatitudeDeg);
/// The highest exposure the camera takes under the physical sky (the old renderer's): a moonlit night is
/// some 400,000 times darker than the day
inline constexpr float kMostSkyExposure = 1e8f;
/// The least it takes there
inline constexpr float kLeastSkyExposure = 0.01f;
/// The exposure the camera takes for the look's `exposure` under the physical sky (the old app's
/// cameraReading, simple exposure): times the meter's for the sun going (sunExposure), and with the light
/// the clouds take given back, while the exposure follows the sun; within kLeastSkyExposure to
/// kMostSkyExposure. `exposure` as it is for any other environment, or while it doesn't follow the sun.
float skyExposure(const Surroundings& surroundings, float exposure, const CloudReading& reading, double latitudeDeg = kLatitudeDeg);

}  // namespace fv::scene
