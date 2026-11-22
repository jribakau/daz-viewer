#include "engine/scene/sky_light.hpp"

#include "engine/scene/moon.hpp"
#include "engine/scene/surroundings.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace fv::scene {

namespace {
constexpr double kRad = std::numbers::pi / 180.0;
// the least mean shading of the moon's face that is drawn: under it, the moon is new
constexpr double kLeastFaceShade = 1e-6;
// the sun still gives the moonlit sky its twilight down to this, degrees
constexpr float kTwilightGoneDeg = -20.0f;
// the moon's sky counts at twilight once it is higher than this, degrees: its glow before it rises
constexpr double kMoonRisingDeg = -2.0;
// the clouds' light is held within these: 1/1000, ten stops, the darkest a deck could make the day, which
// the exposure's own range bounds anyway; 4, where nothing a cloud does to the light reaches
constexpr double kLeastCloudLight = 1e-3;
constexpr double kMostCloudLight  = 4.0;
// the celestial axes' right ascensions and declinations, degrees: RA 0 and 90 on the equator, the pole
constexpr double kQuarterTurnDeg = 90.0;

glm::vec3 toward(double azimuthDeg, double elevationDeg) {
  const double az = azimuthDeg * kRad, el = elevationDeg * kRad;
  return glm::vec3(float(std::cos(el) * std::sin(az)), float(std::sin(el)), float(std::cos(el) * std::cos(az)));
}
}  // namespace

std::array<glm::vec3, 3> celestialAxes(const SkyTurn& clock, double latitudeDeg) {
  // a celestial direction's place in the scene: its hour angle from the sidereal time, its height and
  // its swing from the meridian's south (as sunAt has the sun's), turned by `turn`
  const double phi = latitudeDeg * kRad;
  const auto   at  = [&](double raDeg, double decDeg) {
    const double h     = (clock.siderealTime - raDeg) * kRad;
    const double delta = decDeg * kRad;
    const double el =
        std::asin(std::clamp(std::sin(phi) * std::sin(delta) + std::cos(phi) * std::cos(delta) * std::cos(h), -1.0, 1.0));
    const double swing = std::atan2(std::sin(h) * std::cos(delta),
                                    std::cos(h) * std::cos(delta) * std::sin(phi) - std::sin(delta) * std::cos(phi));
    return toward(clock.turn + swing / kRad, el / kRad);
  };
  return {at(0.0, 0.0), at(kQuarterTurnDeg, 0.0), at(0.0, kQuarterTurnDeg)};
}

SkyLight skyLightOf(const Surroundings& s, double latitudeDeg) {
  SkyLight light;
  if(s.environment.source != Environment::Source::Sky)
    return light;
  light.on                             = true;
  light.toSun                          = s.sun.direction();
  light.toLight                        = light.toSun;
  const std::optional<MoonPlace> place = moonPlace(s, latitudeDeg);
  light.lightIsMoon                    = place && place->light;
  light.sunScale = light.lightIsMoon ? 1.0f : s.sun.on ? s.sun.intensity / Sun::kDefaultIntensity : 0.0f;
  if(place) {
    const glm::vec3 toMoon = toward(place->azimuth, place->elevation);
    const double    angle  = moon::phaseAngle(light.toSun, toMoon);
    const double    share  = moon::lightShare(angle);
    const double    scale  = light.lightIsMoon ? share : 1.0;
    const double    mean   = moon::meanFaceShade(angle);
    light.lightScale       = float(scale);
    light.toMoon           = toMoon;
    light.moonScale        = mean > kLeastFaceShade ? float(share / scale / mean) : 0.0f;
    light.moonEarthshine   = float(moon::kFullShare * moon::earthshineShare(angle) / scale);
    if(light.lightIsMoon) {
      // the moon is the light: the sun's twilight beside it, until it is too far down to give any
      light.toLight     = toMoon;
      light.toSecond    = light.toSun;
      light.secondScale = s.sun.elevationDeg > kTwilightGoneDeg ? float(1.0 / scale) : 0.0f;
    } else if(s.sun.elevationDeg < 0.0f && place->elevation > kMoonRisingDeg) {
      // the moon's sky at twilight; by day it is under a hundred-thousandth of the sun's
      light.toSecond    = toMoon;
      light.secondScale = float(share);
    }
  }
  light.celestial  = celestialAxes(skyTurn(s.sun, s.sky, latitudeDeg), latitudeDeg);
  light.nightScale = s.sky.night && s.sun.elevationDeg < 0.0f ? 1.0f / light.lightScale : 0.0f;
  return light;
}

double cloudLight(const Surroundings& s, const CloudReading& reading, double latitudeDeg) {
  if(s.environment.source != Environment::Source::Sky)
    return 1.0;
  const double share = std::clamp(skyShare(s, latitudeDeg), 0.0, 1.0);
  return std::clamp(share * reading.sky + (1.0 - share) * reading.sun, kLeastCloudLight, kMostCloudLight);
}

float skyExposure(const Surroundings& s, float exposure, const CloudReading& reading, double latitudeDeg) {
  if(s.environment.source != Environment::Source::Sky || !s.sky.exposureFollowsSun)
    return exposure;
  const double metered = double(exposure) * sunExposure(s, latitudeDeg) / cloudLight(s, reading, latitudeDeg);
  return float(std::clamp(metered, double(kLeastSkyExposure), double(kMostSkyExposure)));
}

}  // namespace fv::scene
