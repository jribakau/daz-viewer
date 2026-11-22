#include "engine/world/map_view.hpp"

#include <algorithm>
#include <cmath>

namespace fv::world {

namespace {

constexpr double kPi     = 3.14159265358979323846;
constexpr double kDegree = kPi / 180.0;
constexpr double kTurn   = 360.0;
constexpr double kHalf   = 180.0;
constexpr double kPole   = 90.0;
/// The grid's steps, degrees, the coarsest first; past them, kFinestGrid
constexpr double kGridSteps[] = {30, 15, 10, 5, 2, 1, 0.5, 0.2, 0.1, 0.05, 0.02, 0.01};
constexpr double kFinestGrid  = 0.005;
/// A point's outline: a cap at an arc's ends this many steps a half turn, at the least
constexpr int kLeastCapSteps = 8;

glm::dvec3 dirOf(glm::dvec2 at) {
  const double lat = at.x * kDegree, lon = at.y * kDegree;
  return {std::cos(lat) * std::cos(lon), std::sin(lat), std::cos(lat) * std::sin(lon)};
}

glm::dvec2 latLonOf(const glm::dvec3& d) {
  const double l = glm::length(d);
  return {std::asin(std::clamp(d.y / l, -1.0, 1.0)) / kDegree, std::atan2(d.z, d.x) / kDegree};
}

/// Two unit directions square to `d`
void tangents(const glm::dvec3& d, glm::dvec3& a, glm::dvec3& b) {
  a = glm::normalize(glm::cross(std::abs(d.y) < 0.9 ? glm::dvec3(0, 1, 0) : glm::dvec3(1, 0, 0), d));
  b = glm::cross(d, a);
}

}  // namespace

double wrapLongitude(double longitude) {
  return longitude - kTurn * std::round(longitude / kTurn);
}

glm::dvec2 centreOf(const MapWindow& v) {
  return {(v.south + v.north) / 2.0, (v.west + v.east) / 2.0};
}

MapWindow viewAround(glm::dvec2 centre, double tall, double width, double height) {
  const double t      = std::clamp(tall, kLeastWindow, kHalf);
  const double south  = std::clamp(centre.x - t / 2.0, -kPole, kPole - t);
  const double north  = south + t;
  const double middle = (south + north) / 2.0;
  const double wide = std::min(kTurn, (t * (width / std::max(height, 1.0))) / std::max(std::cos(middle * kDegree), kLeastCosine));
  return {.west = centre.y - wide / 2.0, .east = centre.y + wide / 2.0, .south = south, .north = north};
}

MapWindow wholePlanet(double width, double height) {
  const double tall = std::min(kHalf, (kTurn * height) / std::max(width, 1.0));
  return {.west = -kHalf, .east = kHalf, .south = -tall / 2.0, .north = tall / 2.0};
}

MapWindow square(const MapWindow& v, double width, double height) {
  return viewAround(centreOf(v), v.north - v.south, width, height);
}

glm::dvec2 pointIn(const MapWindow& v, double width, double height, glm::dvec2 at) {
  const double middle = (v.west + v.east) / 2.0;
  const double lon    = at.y + kTurn * std::round((middle - at.y) / kTurn);
  return {((lon - v.west) / (v.east - v.west)) * width, ((v.north - at.x) / (v.north - v.south)) * height};
}

glm::dvec2 latLonAt(const MapWindow& v, double width, double height, double x, double y) {
  return {v.north - ((v.north - v.south) * y) / height, wrapLongitude(v.west + ((v.east - v.west) * x) / width)};
}

MapWindow zoomAt(const MapWindow& v, double width, double height, double x, double y, double factor, double least) {
  const glm::dvec2 at(v.north - ((v.north - v.south) * y) / height, v.west + ((v.east - v.west) * x) / width);
  const double     tall   = std::clamp((v.north - v.south) * factor, least, kHalf);
  const double     north  = std::clamp(at.x + (tall * y) / height, -kPole + tall, kPole);
  const double     south  = north - tall;
  const double     middle = (south + north) / 2.0;
  const double wide = std::min(kTurn, (tall * (width / height)) / std::max(std::cos(middle * kDegree), kLeastCosine));
  const double west = at.y - (wide * x) / width;
  return {.west = west, .east = west + wide, .south = south, .north = north};
}

MapWindow panBy(const MapWindow& v, double width, double height, double dx, double dy) {
  const double tall  = v.north - v.south;
  const double north = std::clamp(v.north + (dy * tall) / height, -kPole + tall, kPole);
  const double shift = (-dx * (v.east - v.west)) / width;
  // (the longitude kept within a turn of 0, so a long drag never runs it away)
  const double west = wrapLongitude(v.west + shift + (v.east - v.west) / 2.0) - (v.east - v.west) / 2.0;
  return {.west = west, .east = west + (v.east - v.west), .south = north - tall, .north = north};
}

double gridStep(double tall) {
  for(const double step : kGridSteps)
    if(tall / step >= kGridLines)
      return step;
  return kFinestGrid;
}

std::vector<glm::dvec2> outline(glm::dvec2 from, glm::dvec2 to, double widthKm, double radiusKm, int steps) {
  const glm::dvec3        a     = dirOf(from);
  const glm::dvec3        b     = dirOf(to);
  const double            angle = widthKm / radiusKm;
  std::vector<glm::dvec3> ring;
  const double            span = std::acos(std::clamp(glm::dot(a, b), -1.0, 1.0));
  if(span < 1e-9) {
    glm::dvec3 u, w;
    tangents(a, u, w);
    for(int k = 0; k < steps; k++) {
      const double turn = (2.0 * kPi * k) / steps;
      ring.push_back(glm::normalize(a * std::cos(angle) + (u * std::cos(turn) + w * std::sin(turn)) * std::sin(angle)));
    }
  } else {
    // along one side, round the far end, back along the other, round the near end
    const glm::dvec3 n = glm::normalize(glm::cross(a, b));
    const auto at   = [&](double t) { return glm::normalize(a * std::sin((1.0 - t) * span) + b * std::sin(t * span)); };
    const int  half = std::max(kLeastCapSteps, int(std::lround(steps / 4.0)));
    const auto side = [&](double s) {
      for(int k = 0; k <= half; k++) {
        const double t = s > 0 ? double(k) / half : 1.0 - double(k) / half;
        ring.push_back(glm::normalize(at(t) * std::cos(angle) + n * (s * std::sin(angle))));
      }
    };
    const auto cap = [&](const glm::dvec3& centre, double start) {
      // half a circle about an end, from one side (+n) to the other, outward
      const glm::dvec3 along = glm::normalize(glm::cross(n, centre));
      for(int k = 1; k < half; k++) {
        const double     turn = start + (kPi * k) / half;
        const glm::dvec3 dir  = n * std::cos(turn) + along * std::sin(turn);
        ring.push_back(glm::normalize(centre * std::cos(angle) + dir * std::sin(angle)));
      }
    };
    side(1.0);
    cap(b, 0.0);
    side(-1.0);
    cap(a, kPi);
  }
  // longitudes that run on: each within half a turn of the one before
  std::vector<glm::dvec2> out;
  for(const glm::dvec3& d : ring) {
    const glm::dvec2 ll     = latLonOf(d);
    const double     before = out.empty() ? ll.y : out.back().y;
    out.push_back({ll.x, ll.y + kTurn * std::round((before - ll.y) / kTurn)});
  }
  return out;
}

double distanceKm(glm::dvec2 a, glm::dvec2 b, double radiusKm) {
  return std::acos(std::clamp(glm::dot(dirOf(a), dirOf(b)), -1.0, 1.0)) * radiusKm;
}

double distanceFromLineKm(glm::dvec2 p, glm::dvec2 from, glm::dvec2 to, double radiusKm) {
  const glm::dvec3 d      = dirOf(p);
  const glm::dvec3 a      = dirOf(from);
  const glm::dvec3 b      = dirOf(to);
  const glm::dvec3 across = glm::cross(a, b);
  const double     l      = glm::length(across);
  if(l < 1e-12)
    return distanceKm(p, from, radiusKm);
  const glm::dvec3 n = across / l;
  // the nearest point of the great circle, if it lies between the ends; else the nearer end
  const glm::dvec3 onCircle = glm::normalize(d - n * glm::dot(d, n));
  const bool       within = glm::dot(glm::cross(a, onCircle), n) >= 0.0 && glm::dot(glm::cross(onCircle, b), n) >= 0.0;
  if(within)
    return std::asin(std::clamp(std::abs(glm::dot(d, n)), 0.0, 1.0)) * radiusKm;
  return std::min(distanceKm(p, from, radiusKm), distanceKm(p, to, radiusKm));
}

}  // namespace fv::world
