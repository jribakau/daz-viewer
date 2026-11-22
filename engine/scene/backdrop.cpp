#include "engine/scene/backdrop.hpp"

#include "engine/scene/math.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace fv::scene {

namespace {
constexpr double kTurnDeg     = 360.0;
constexpr double kHalfTurnDeg = 180.0;
}  // namespace

double wrapDegrees(double degrees) {
  if(!std::isfinite(degrees))
    return 0.0;
  const double turned = std::fmod(std::fmod(degrees + kHalfTurnDeg, kTurnDeg) + kTurnDeg, kTurnDeg);
  return turned - kHalfTurnDeg;
}

BackdropBody BackdropBody::held() const {
  BackdropBody b = *this;
  b.radiusKm     = kRadiusKm.held(std::isfinite(radiusKm) ? radiusKm : kDefaultRadiusKm);
  b.distanceKm =
      std::max(kDistanceKm.held(std::isfinite(distanceKm) ? distanceKm : kDefaultDistanceKm), kNearestRadii * b.radiusKm);
  b.azimuthDeg   = wrapDegrees(azimuthDeg);
  b.elevationDeg = kElevationDeg.held(std::isfinite(elevationDeg) ? elevationDeg : kDefaultElevationDeg);
  b.color &= 0xffffffu;
  return b;
}

glm::dvec3 BackdropBody::direction() const {
  const double az = azimuthDeg * double(kDegree), el = elevationDeg * double(kDegree);
  return {std::cos(el) * std::sin(az), std::sin(el), std::cos(el) * std::cos(az)};
}

double BackdropBody::acrossDeg() const {
  return 2.0 * std::asin(std::min(1.0, radiusKm / std::max(distanceKm, 1e-9))) / double(kDegree);
}

Backdrop Backdrop::held() const {
  Backdrop   b    = *this;
  const auto held = [](double value, BackdropRange range, double otherwise) {
    return range.held(std::isfinite(value) ? value : otherwise);
  };
  b.seed     = std::clamp(seed, 0, kSeeds);
  b.size     = held(size, kSize, kDefaultSize);
  b.density  = held(density, kDensity, kDefaultDensity);
  b.relief   = held(relief, kRelief, kDefaultRelief);
  b.air      = held(air, kAir, kDefaultAir);
  b.wind     = held(wind, kWind, kDefaultWind);
  b.windFrom = wrapDegrees(windFrom);
  b.radiusKm = held(radiusKm, kRadiusKm, kDefaultRadiusKm);
  b.sea      = held(sea, kSea, kDefaultSea);
  b.waves    = held(waves, kWaves, kDefaultWaves);
  b.places   = held(places, kPlaces, kDefaultPlaces);
  if(!b.planet.empty() && !isPlanetName(b.planet))
    b.planet.clear();
  if(b.bodies.size() > kMostBodies)
    b.bodies.resize(kMostBodies);
  for(BackdropBody& body : b.bodies)
    body = body.held();
  return b;
}

int nextBackdropSeed(int seed) {
  return (std::clamp(seed, 0, Backdrop::kSeeds) + 1) % (Backdrop::kSeeds + 1);
}

bool isPlanetName(const std::string& name) {
  return !name.empty() && name.size() <= Backdrop::kMostPlanetName
         && std::ranges::all_of(name, [](unsigned char c) { return std::isalnum(c) || c == '-' || c == '_'; });
}

}  // namespace fv::scene
