// The backdrop's record (scene/backdrop.hpp): each value held in the old renderer's ranges, a body clear
// of the figures, degrees taken round, the seed's next, a planet file's name.

#include "engine/scene/backdrop.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

namespace fv::scene {
namespace {

TEST(Backdrop, ItsValuesAreHeldInTheirRanges) {
  Backdrop b;
  b.size     = 1.0;
  b.density  = 9.0;
  b.relief   = -1.0;
  b.air      = 50.0;
  b.wind     = std::numeric_limits<double>::quiet_NaN();
  b.windFrom = 450.0;
  b.radiusKm = 1000.0;
  b.sea      = 1.0;
  b.waves    = 2.0;
  b.places   = -3.0;
  b.seed     = -5;
  b.planet   = "../home";
  b.bodies.resize(6);
  const Backdrop held = b.held();
  EXPECT_EQ(held.size, Backdrop::kSize.from);
  EXPECT_EQ(held.density, Backdrop::kDensity.to);
  EXPECT_EQ(held.relief, 0.0);
  EXPECT_EQ(held.air, Backdrop::kAir.to);
  EXPECT_EQ(held.wind, Backdrop::kDefaultWind);  // not a number: the default
  EXPECT_DOUBLE_EQ(held.windFrom, 90.0);         // round once
  EXPECT_EQ(held.radiusKm, Backdrop::kRadiusKm.to);
  EXPECT_EQ(held.sea, Backdrop::kSea.to);
  EXPECT_EQ(held.waves, 1.0);
  EXPECT_EQ(held.places, 0.0);
  EXPECT_EQ(held.seed, 0);
  EXPECT_TRUE(held.planet.empty()) << "nothing of a path in a planet's name";
  EXPECT_EQ(held.bodies.size(), Backdrop::kMostBodies);
  // the defaults are the old app's, and within their ranges
  EXPECT_EQ(Backdrop{}.held(), Backdrop{});
}

TEST(Backdrop, ABodyStandsClearOfTheFigures) {
  BackdropBody b;
  b.radiusKm   = 100.0;
  b.distanceKm = 50.0;
  b.azimuthDeg = -190.0;
  EXPECT_EQ(b.held().distanceKm, 200.0) << "no nearer than twice its radius";
  EXPECT_DOUBLE_EQ(b.held().azimuthDeg, 170.0);
  // a moon of ours: half a degree across
  b.radiusKm   = 1737.4;
  b.distanceKm = 384400.0;
  EXPECT_NEAR(b.acrossDeg(), 0.518, 1e-3);
  // the sun's way: azimuth from +Z toward +X, elevation up
  b.azimuthDeg   = 90.0;
  b.elevationDeg = 0.0;
  EXPECT_NEAR(b.direction().x, 1.0, 1e-12);
  b.elevationDeg = 90.0;
  EXPECT_NEAR(b.direction().y, 1.0, 1e-12);
}

TEST(Backdrop, DegreesAreTakenRoundAndSeedsWrap) {
  EXPECT_DOUBLE_EQ(wrapDegrees(180.0), -180.0);
  EXPECT_DOUBLE_EQ(wrapDegrees(-180.0), -180.0);
  EXPECT_DOUBLE_EQ(wrapDegrees(359.0), -1.0);
  EXPECT_DOUBLE_EQ(wrapDegrees(-725.0), -5.0);
  EXPECT_EQ(nextBackdropSeed(1), 2);
  EXPECT_EQ(nextBackdropSeed(Backdrop::kSeeds), 0);
  EXPECT_TRUE(isPlanetName("home"));
  EXPECT_TRUE(isPlanetName("my_planet-2"));
  EXPECT_FALSE(isPlanetName(""));
  EXPECT_FALSE(isPlanetName("a/b"));
  EXPECT_FALSE(isPlanetName(std::string(Backdrop::kMostPlanetName + 1, 'x')));
}

}  // namespace
}  // namespace fv::scene
