#include "engine/scene/sun_dial.hpp"

#include "engine/scene/surroundings.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace fv::scene {

namespace {
constexpr double kRad         = std::numbers::pi / 180.0;
constexpr double kRightAngle  = 90.0;
constexpr double kHalfTurnDeg = 180.0;
constexpr double kFullTurnDeg = 360.0;
// a place this near the dial's centre, or a camera this near straight above its target, has no azimuth
constexpr double kNoAzimuth = 1e-6;
// how a light's place against the camera is named, degrees off the camera's side: within 20 of it front
// light, past 160 back light; three-quarter to 65, side to 115, rim past it; overhead from 80 up
constexpr double kFrontWithin      = 20.0;
constexpr double kBackFrom         = 160.0;
constexpr double kThreeQuarterUpTo = 65.0;
constexpr double kSideUpTo         = 115.0;
constexpr double kOverheadFrom     = 80.0;
}  // namespace

double wrapAzimuth(double a) {
  const double w = std::fmod(std::fmod(a + kHalfTurnDeg, kFullTurnDeg) + kFullTurnDeg, kFullTurnDeg) - kHalfTurnDeg;
  return w == -kHalfTurnDeg && a > 0.0 ? kHalfTurnDeg : w;
}

glm::dvec2 dialPoint(double azimuthDeg, double elevationDeg) {
  const double r = (kRightAngle - elevationDeg) / kRightAngle;
  return {r * std::sin(azimuthDeg * kRad), r * std::cos(azimuthDeg * kRad)};
}

DialAngles dialAngles(double x, double y, double keepAzimuthDeg) {
  const double r         = std::hypot(x, y);
  const double elevation = std::clamp(kRightAngle - kRightAngle * r, kDialLowestDeg, kRightAngle);
  return {r < kNoAzimuth ? keepAzimuthDeg : std::atan2(x, y) / kRad, elevation};
}

std::optional<double> viewAzimuth(const glm::vec3& eye, const glm::vec3& target) {
  const double dx = double(eye.x) - target.x, dz = double(eye.z) - target.z;
  if(std::hypot(dx, dz) < kNoAzimuth)
    return std::nullopt;
  return std::atan2(dx, dz) / kRad;
}

std::optional<std::vector<DialPlace>> dayArc(const Sun& sun, const Sky& sky, int steps, double latitudeDeg) {
  if(!sky.hour || steps < 1)
    return std::nullopt;
  const DayRange         day  = dayRange(sky.season, latitudeDeg);
  const double           from = sunAt(*sky.hour, sky.season, latitudeDeg).swing;
  std::vector<DialPlace> arc;
  arc.reserve(size_t(steps) + 1);
  for(int i = 0; i <= steps; ++i) {
    const SunAt s = sunAt(day.first + (day.last - day.first) * i / steps, sky.season, latitudeDeg);
    arc.push_back({wrapAzimuth(sun.azimuthDeg + s.swing - from), s.elevation});
  }
  return arc;
}

std::vector<DialStop> dayStops(const Sun& sun, const Sky& sky, double latitudeDeg) {
  std::vector<DialStop> stops;
  if(!sky.hour)
    return stops;
  const double from = sunAt(*sky.hour, sky.season, latitudeDeg).swing;
  for(const TimeStop& stop : timeStops()) {
    const double hour = stopHour(stop, sky.season, latitudeDeg);
    const SunAt  s    = sunAt(hour, sky.season, latitudeDeg);
    if(s.elevation >= kDialLowestDeg)
      stops.push_back({&stop, hour, {wrapAzimuth(sun.azimuthDeg + s.swing - from), s.elevation}});
  }
  return stops;
}

std::string lightFromView(double azimuthDeg, double elevationDeg, std::optional<double> view) {
  const double      rel    = wrapAzimuth(azimuthDeg - view.value_or(0.0));
  const double      off    = std::abs(rel);
  const char*       side   = rel > 0.0 ? "right" : "left";
  const std::string height = elevationDeg < 0.0 ? std::format("{}° under the horizon", std::lround(-elevationDeg)) :
                                                  std::format("{}° up", std::lround(elevationDeg));
  if(elevationDeg >= kOverheadFrom)
    return "Overhead, " + height;
  if(off <= kFrontWithin)
    return "Front light, " + height;
  if(off >= kBackFrom)
    return "Back light, " + height;
  const char* from = view ? "the camera's" : "the figure's";
  const char* kind = off < kThreeQuarterUpTo ? "Three-quarter light" : off <= kSideUpTo ? "Side light" : "Rim light";
  return std::format("{} from {} {}, {}", kind, from, side, height);
}

}  // namespace fv::scene
