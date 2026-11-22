#pragma once

#include "engine/scene/sky.hpp"
#include "engine/scene/sun_path.hpp"

#include <glm/glm.hpp>

#include <optional>
#include <string>
#include <vector>

namespace fv::scene {

/// The sun dial's geometry (the old app's sunDial.ts): the sun's direction drawn from above, as a plan of
/// the scene. The horizon is the rim, the zenith the centre; the figure's front (+Z, azimuth 0) is at the
/// bottom and +X to the right, as the front view has them, so the camera's place on the rim reads as the
/// picture does. A dial's horizon has radius 1: x to the right, y down.

/// The lowest the dial takes the sun, degrees: the Elevation slider's under any sky but the physical
inline constexpr double kDialLowestDeg = -10.0;

/// Degrees into -180 to 180, 180 itself kept where it came from above 0
double wrapAzimuth(double degrees);
/// A direction's place on the dial
glm::dvec2 dialPoint(double azimuthDeg, double elevationDeg);
/// A place on the dial back to a direction, the elevation held to the dial's range; at the very centre
/// the azimuth stays `keepAzimuthDeg`
struct DialAngles {
  double azimuth   = 0.0;
  double elevation = 0.0;
};
DialAngles dialAngles(double x, double y, double keepAzimuthDeg = 0.0);
/// Where a camera at `eye` looks from round `target`, as an azimuth; none for one looking straight down
/// or up
std::optional<double> viewAzimuth(const glm::vec3& eye, const glm::vec3& target);

/// A point of the sun's day as the dial draws it
struct DialPlace {
  double azimuth   = 0.0;
  double elevation = 0.0;
};
/// The physical sky's day: the sun's path through the season, turned to the heading its azimuth gives it
/// (putSunAt), twilight to twilight, `steps` + 1 points; none while the sun has no hour
std::optional<std::vector<DialPlace>> dayArc(const Sun& sun, const Sky& sky, int steps = 48, double latitudeDeg = kLatitudeDeg);
/// A time stop on that path, where the dial marks it
struct DialStop {
  const TimeStop* stop = nullptr;
  double          hour = 0.0;
  DialPlace       place;
};
/// The stops on that path that the dial shows (those of the night are off it)
std::vector<DialStop> dayStops(const Sun& sun, const Sky& sky, double latitudeDeg = kLatitudeDeg);
/// Where the light comes from as the picture has it, in a photographer's words: front, three-quarter,
/// side, rim or back light, from the camera's left or right, and how high. `view`, the camera's azimuth
/// (viewAzimuth); without one, the figure's front stands in for it.
std::string lightFromView(double azimuthDeg, double elevationDeg, std::optional<double> view);

}  // namespace fv::scene
