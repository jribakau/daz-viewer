#pragma once

#include <glm/glm.hpp>

#include <vector>

/// The World tab's map as a window of latitude and longitude (the old app's planetMap.ts): where a
/// latitude and longitude are in a picture of it, zooming about a point, panning, the grid's spacing, and
/// the outline of a feature or a region on the sphere. Degrees as a planet file writes them: x latitude,
/// y longitude; a window's longitude may run past ±180, and is taken round. A pixel spans the window's
/// longitude over its width, so a window is true to shape at its middle when its longitude spans its
/// latitude's times its width over its height, over the cosine of its middle's latitude (`square`).
namespace fv::world {

/// Degrees: west to east, south to north
struct MapWindow {
  double west                               = -180.0;
  double east                               = 180.0;
  double south                              = -90.0;
  double north                              = 90.0;
  bool   operator==(const MapWindow&) const = default;
};

/// A window's least height, degrees, whatever the planet: the map comes no nearer
inline constexpr double kLeastWindow = 1e-4;
/// The longitude is never stretched past this over the cosine of a latitude, so a window by a pole
/// doesn't span more than once round
inline constexpr double kLeastCosine = 0.05;

/// A longitude in -180 to 180
double     wrapLongitude(double longitude);
glm::dvec2 centreOf(const MapWindow& window);
/// A window `tall` degrees of latitude about `centre`, true to shape at its middle for a picture `width`
/// by `height`: never past a pole (it moves instead), never more than once round
MapWindow viewAround(glm::dvec2 centre, double tall, double width, double height);
/// The whole planet, once round, its poles cut where the picture is wider than two to one
MapWindow wholePlanet(double width, double height);
/// The same window made true to shape at its middle (after a pan north or south)
MapWindow square(const MapWindow& window, double width, double height);
/// Where a latitude and longitude are in the picture, pixels from its north-west corner
glm::dvec2 pointIn(const MapWindow& window, double width, double height, glm::dvec2 at);
/// The latitude and longitude at a point of the picture
glm::dvec2 latLonAt(const MapWindow& window, double width, double height, double x, double y);
/// Zoomed by `factor` (under 1 nearer) about the point (x, y), which stays where it is; never nearer than
/// `least` degrees tall nor wider than the whole planet
MapWindow zoomAt(const MapWindow& window, double width, double height, double x, double y, double factor, double least);
/// Moved by a drag of (dx, dy) pixels: the ground follows the pointer
MapWindow panBy(const MapWindow& window, double width, double height, double dx, double dy);
/// Degrees between grid lines for a window `tall` degrees: a few lines across it
double gridStep(double tall);
/// How many grid lines a window has across it at the least: a step is the largest that leaves this many
inline constexpr double kGridLines = 3.5;
/// The edge of what reaches `widthKm` from the line of a feature or a region (a point where `from` and `to`
/// are the same, else the short arc between them) on a planet of `radiusKm`: a closed ring of latitudes and
/// longitudes, its longitudes running on without a jump at ±180
std::vector<glm::dvec2> outline(glm::dvec2 from, glm::dvec2 to, double widthKm, double radiusKm, int steps = 72);
/// Kilometres between two latitudes and longitudes on a planet of `radiusKm`
double distanceKm(glm::dvec2 a, glm::dvec2 b, double radiusKm);
/// Kilometres from a latitude and longitude to the line of a feature or a region, as features.hpp's
/// distanceFrom measures it
double distanceFromLineKm(glm::dvec2 p, glm::dvec2 from, glm::dvec2 to, double radiusKm);

}  // namespace fv::world
