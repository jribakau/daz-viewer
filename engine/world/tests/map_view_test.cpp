// The World tab's map as a window of latitude and longitude (world/map_view.hpp, the old app's
// planetMap.ts): a point and its pixel go back and forth, zooming keeps the point under the pointer,
// a pan moves the ground with it, the whole planet and a window about a point, the grid's spacing, and
// a feature's outline as far as it reaches.

#include "engine/world/map_view.hpp"

#include "engine/world/chart.hpp"
#include "engine/world/features.hpp"

#include <gtest/gtest.h>

#include <cmath>

namespace W = fv::world;

TEST(WorldMapView, APointAndItsPixelGoBackAndForth) {
  const W::MapWindow v = W::viewAround({30.0, 14.0}, 10.0, 800.0, 600.0);
  EXPECT_NEAR(W::centreOf(v).x, 30.0, 1e-9);
  EXPECT_NEAR(v.north - v.south, 10.0, 1e-9);
  // true to shape at its middle: as many km a pixel across as up
  EXPECT_NEAR((v.east - v.west) * std::cos(30.0 * 3.14159265358979 / 180.0) / 800.0, 10.0 / 600.0, 1e-9);
  for(const glm::dvec2 at : {glm::dvec2(30.0, 14.0), glm::dvec2(27.5, 11.0), glm::dvec2(34.0, 19.5)}) {
    const glm::dvec2 p    = W::pointIn(v, 800.0, 600.0, at);
    const glm::dvec2 back = W::latLonAt(v, 800.0, 600.0, p.x, p.y);
    EXPECT_NEAR(back.x, at.x, 1e-9);
    EXPECT_NEAR(back.y, at.y, 1e-9);
  }
  // past ±180, taken round
  const W::MapWindow date{.west = 170.0, .east = 190.0, .south = -10.0, .north = 10.0};
  EXPECT_NEAR(W::pointIn(date, 200.0, 100.0, {0.0, -175.0}).x, 150.0, 1e-9);
  EXPECT_NEAR(W::latLonAt(date, 200.0, 100.0, 150.0, 50.0).y, -175.0, 1e-9);
  // and the chart's image lays its pixels the same way
  const W::ChartView chart{.west = v.west, .east = v.east, .south = v.south, .north = v.north, .width = 800, .height = 600};
  const glm::dvec2 p = W::chartPoint(chart, W::directionOf(27.5, 11.0));
  EXPECT_NEAR(p.x, W::pointIn(v, 800.0, 600.0, {27.5, 11.0}).x, 1e-6);
  EXPECT_NEAR(p.y, W::pointIn(v, 800.0, 600.0, {27.5, 11.0}).y, 1e-6);
}

TEST(WorldMapView, AZoomKeepsThePointUnderThePointerAndAPanMovesTheGround) {
  const W::MapWindow v      = W::viewAround({0.0, 0.0}, 40.0, 800.0, 400.0);
  const glm::dvec2   under  = W::latLonAt(v, 800.0, 400.0, 200.0, 100.0);
  const W::MapWindow nearer = W::zoomAt(v, 800.0, 400.0, 200.0, 100.0, 0.5, 0.01);
  EXPECT_NEAR(nearer.north - nearer.south, 20.0, 1e-9);
  const glm::dvec2 still = W::latLonAt(nearer, 800.0, 400.0, 200.0, 100.0);
  EXPECT_NEAR(still.x, under.x, 1e-9);
  EXPECT_NEAR(still.y, under.y, 1e-9);
  // never nearer than the least, nor more than the planet
  EXPECT_NEAR(W::zoomAt(v, 800.0, 400.0, 400.0, 200.0, 1e-9, 0.01).north
                  - W::zoomAt(v, 800.0, 400.0, 400.0, 200.0, 1e-9, 0.01).south,
              0.01, 1e-12);
  EXPECT_LE(W::zoomAt(v, 800.0, 400.0, 400.0, 200.0, 100.0, 0.01).north
                - W::zoomAt(v, 800.0, 400.0, 400.0, 200.0, 100.0, 0.01).south,
            180.0);
  // a drag right and down: what was at the pointer follows it
  const W::MapWindow moved = W::panBy(v, 800.0, 400.0, 100.0, 50.0);
  const glm::dvec2   there = W::latLonAt(moved, 800.0, 400.0, 300.0, 150.0);
  EXPECT_NEAR(there.x, under.x, 1e-9);
  EXPECT_NEAR(there.y, under.y, 1e-9);
  // never past a pole
  const W::MapWindow up = W::panBy(v, 800.0, 400.0, 0.0, 1e6);
  EXPECT_LE(up.north, 90.0);
}

TEST(WorldMapView, TheWholePlanetAndItsGrid) {
  const W::MapWindow whole = W::wholePlanet(1000.0, 500.0);
  EXPECT_EQ(whole, (W::MapWindow{.west = -180.0, .east = 180.0, .south = -90.0, .north = 90.0}));
  const W::MapWindow wide = W::wholePlanet(1000.0, 250.0);
  EXPECT_EQ(wide.north, 45.0) << "its poles cut where the picture is wider than two to one";
  EXPECT_EQ(W::gridStep(180.0), 30.0);
  EXPECT_EQ(W::gridStep(20.0), 5.0);
  EXPECT_EQ(W::gridStep(0.01), 0.005);
  EXPECT_NEAR(W::wrapLongitude(190.0), -170.0, 1e-12);
}

TEST(WorldMapView, AFeaturesOutlineIsAsFarAsItReaches) {
  constexpr double kRadius = 100.0;
  // a point's ring: every point of it its width off
  for(const glm::dvec2& p : W::outline({30.0, 14.0}, {30.0, 14.0}, 16.0, kRadius))
    EXPECT_NEAR(W::distanceKm(p, {30.0, 14.0}, kRadius), 16.0, 1e-6);
  // an arc's: its width off the line, its longitudes running on
  const std::vector<glm::dvec2> ring = W::outline({38.0, -12.0}, {-8.0, 18.0}, 16.0, kRadius);
  ASSERT_GT(ring.size(), 30u);
  for(const glm::dvec2& p : ring)
    EXPECT_NEAR(W::distanceFromLineKm(p, {38.0, -12.0}, {-8.0, 18.0}, kRadius), 16.0, 1e-3);
  for(size_t i = 1; i < ring.size(); i++)
    EXPECT_LT(std::abs(ring[i].y - ring[i - 1].y), 180.0);
  // a point on the line is on it; past an end, its distance from the end
  EXPECT_NEAR(W::distanceFromLineKm({38.0, -12.0}, {38.0, -12.0}, {-8.0, 18.0}, kRadius), 0.0, 1e-9);
  EXPECT_NEAR(W::distanceFromLineKm({48.0, -12.0}, {38.0, -12.0}, {-8.0, 18.0}, kRadius),
              W::distanceKm({48.0, -12.0}, {38.0, -12.0}, kRadius), 1.0);
}
