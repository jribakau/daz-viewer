// The sun's and the moon's clock, the sky's meter and the sun dial, against the old app's sunPath.ts and
// sunDial.ts: each expected value is what those functions give for the same input (node, 2026-11-22).
#include "engine/scene/moon.hpp"
#include "engine/scene/sky_light.hpp"
#include "engine/scene/sun_dial.hpp"
#include "engine/scene/sun_path.hpp"
#include "engine/scene/surroundings.hpp"

#include <gtest/gtest.h>

#include <cmath>

using namespace fv::scene;

namespace {
// what the old app's numbers are within: float storage of the sun's angles and the hour
constexpr double kClose = 1e-4;

Surroundings sky(float azimuth, float elevation, std::optional<float> hour) {
  Surroundings s;
  s.environment.source = Environment::Source::Sky;
  s.sun.azimuthDeg     = azimuth;
  s.sun.elevationDeg   = elevation;
  s.sky.hour           = hour;
  return s;
}
}  // namespace

TEST(SunPath, TheSunStandsWhereTheOldAppsClockPutIt) {
  EXPECT_NEAR(sunAt(12, Season::Summer).elevation, 68.44, 1e-9);  // 90 - 45 + 23.44
  EXPECT_NEAR(sunAt(12, Season::Summer).swing, 0.0, 1e-9);
  EXPECT_NEAR(sunAt(9, Season::Summer).elevation, 47.73290813935032, 1e-9);
  EXPECT_NEAR(sunAt(9, Season::Summer).swing, -74.70160029560444, 1e-9);
  EXPECT_NEAR(sunAt(15, Season::Winter).elevation, 10.221824639562934, 1e-9);
  EXPECT_NEAR(sunAt(15, Season::Winter).swing, 41.24021079841201, 1e-9);
  EXPECT_NEAR(*hourAt(6, Season::Summer, false), 19.053991165983653, 1e-9);
  EXPECT_NEAR(*hourAt(-2, Season::Equinox, true), 5.811399859167211, 1e-9);
  EXPECT_FALSE(hourAt(80, Season::Summer, false));  // higher than summer's noon
  const DayRange day = dayRange(Season::Summer);
  EXPECT_NEAR(day.first, 3.567299682582627, 1e-9);
  EXPECT_NEAR(day.last, 20.43270031741737, 1e-9);
  EXPECT_NEAR(stopHour(*findStop("golden"), Season::Summer), 19.053991165983653, 1e-9);
  EXPECT_NEAR(stopHour(*findStop("blue"), Season::Winter), 16.731410666110165, 1e-9);
  EXPECT_EQ(stopHour(*findStop("night"), Season::Summer), 24.0);
  EXPECT_EQ(findStop("teatime"), nullptr);
}

TEST(SunPath, TheClockReadsAndIsTypedAsTheOldAppsDid) {
  EXPECT_EQ(clockText(17.0833333), "17:05");
  EXPECT_EQ(clockText(0), "0:00");
  EXPECT_EQ(clockText(23.999), "0:00");
  EXPECT_EQ(clockText(9.5), "9:30");
  EXPECT_EQ(parseClock("17:30"), 17.5);
  EXPECT_EQ(parseClock("17"), 17.0);
  EXPECT_EQ(parseClock(" 9.25 "), 9.25);
  EXPECT_FALSE(parseClock("17:75"));
  EXPECT_FALSE(parseClock("x"));
  EXPECT_FALSE(parseClock(""));
}

TEST(SunPath, AnHourTurnsTheSunAlongItsArc) {
  // from a sun placed by hand the azimuth stays, and it sinks to the hour's height
  Surroundings s = sky(35, 50, std::nullopt);
  putSunAt(s.sun, s.sky, 19.5, Season::Summer);
  EXPECT_NEAR(s.sun.elevationDeg, 1.8917590749693467, kClose);
  EXPECT_NEAR(s.sun.azimuthDeg, 35.0, kClose);
  EXPECT_EQ(s.sky.hour, 19.5f);
  // from an hour, the arc keeps its place round the figure
  s = sky(72.3f, 2.1f, 19.476880735097488f);
  putSunAt(s.sun, s.sky, 9, Season::Winter);
  EXPECT_NEAR(s.sun.elevationDeg, 10.221824639562934, kClose);
  EXPECT_NEAR(s.sun.azimuthDeg, -90.69383008383306, 1e-3);
  EXPECT_EQ(s.sky.season, Season::Winter);
  // past the clock's end it stops there
  putSunAt(s.sun, s.sky, 30, Season::Winter);
  EXPECT_EQ(s.sky.hour, 24.0f);
}

TEST(SunPath, TheHourFollowsTheElevationOnItsSideOfNoon) {
  Sky clock;
  clock.hour = 10.0f;
  EXPECT_NEAR(*followElevation(Sun{.azimuthDeg = 0, .elevationDeg = 30}, clock), 7.313514995122897, kClose);
  EXPECT_FALSE(followElevation(Sun{.azimuthDeg = 0, .elevationDeg = 80}, clock));
  clock.hour.reset();
  EXPECT_NEAR(*followElevation(Sun{.azimuthDeg = 0, .elevationDeg = 30}, clock), 16.686485004877103, kClose);
  // at its own height it keeps its hour
  clock.hour       = 9.0f;
  const float nine = float(sunAt(9, Season::Summer).elevation);
  EXPECT_EQ(followElevation(Sun{.elevationDeg = nine}, clock), 9.0f);
  EXPECT_EQ(clockHour(Sun{.elevationDeg = -30}, Sky{}), 24.0);
}

TEST(SunPath, TheMoonStandsAsFarRoundAsItsPhaseSays) {
  EXPECT_NEAR(moonAt(0, Season::Summer, 0.5).elevation, 21.56, 1e-9);  // a full moon at midnight, as the winter sun
  EXPECT_NEAR(moonAt(18, Season::Equinox, 0.25).elevation, 68.44, 1e-9);
  const Surroundings night = sky(35, -30, 24.0f);
  const auto         place = moonPlace(night);
  ASSERT_TRUE(place);
  EXPECT_NEAR(place->azimuth, -145.0, kClose);
  EXPECT_NEAR(place->elevation, 21.56, kClose);
  EXPECT_NEAR(place->phaseAngle, 8.44, 1e-3);
  EXPECT_NEAR(place->share, 2.0424709576148806e-6, 1e-10);
  EXPECT_TRUE(place->light);
  Surroundings off = night;
  off.sky.moon     = false;
  EXPECT_FALSE(moonPlace(off));
  off.sky.moon           = true;
  off.environment.source = Environment::Source::Studio;
  EXPECT_FALSE(moonPlace(off));
  const SkyTurn turn = skyTurn(night.sun, night.sky);
  EXPECT_NEAR(turn.siderealTime, -90.0, kClose);
  EXPECT_NEAR(turn.turn, -145.0, kClose);
  EXPECT_STREQ(moonPhaseName(0), "New");
  EXPECT_STREQ(moonPhaseName(0.3), "First quarter");
  EXPECT_STREQ(moonPhaseName(0.5), "Full");
  EXPECT_STREQ(moonPhaseName(0.9), "Waning crescent");
}

TEST(SunPath, TheMeterOpensTheExposureAsTheLightGoes) {
  EXPECT_NEAR(skyLight(50), 1.2438315311396886, 1e-9);
  EXPECT_NEAR(skyLight(50, false), 0.361354883527319, 1e-9);
  EXPECT_NEAR(skyLight(-5), 0.000626180529603646, 1e-12);
  EXPECT_NEAR(skyLight(-20), 1.9512195121951217e-10, 1e-18);
  EXPECT_NEAR(skyLight(3.3), 0.23646948683277008, 1e-9);
  // a full moon's night, a sunset behind the figure, and full day
  const SkyMeter night = skyMeter(sky(35, -30, 24.0f));
  EXPECT_NEAR(night.k / 50094.63801349728, 1.0, 1e-4);
  EXPECT_EQ(night.k, night.figure);
  Surroundings dusk = sky(170, 2, std::nullopt);
  dusk.sky.moon     = false;
  EXPECT_NEAR(skyMeter(dusk).k, 1.5508298732427508, 1e-4);
  EXPECT_NEAR(skyMeter(dusk).figure, 5.797050301019245, 1e-4);
  Surroundings day = sky(35, 50, std::nullopt);
  day.sky.moon     = false;
  EXPECT_EQ(skyMeter(day).k, 1.0);
  // not followed, or another environment: as it is
  dusk.sky.exposureFollowsSun = false;
  EXPECT_EQ(sunExposure(dusk), 1.0);
  Surroundings studio;
  EXPECT_EQ(sunExposure(studio), 1.0);
  // the sky's share of a clear day's light, by day and by moonlight
  Surroundings afternoon = sky(170, 30, std::nullopt);
  afternoon.sky.moon     = false;
  EXPECT_NEAR(skyShare(afternoon), 0.2879568002009293, 1e-6);
  EXPECT_NEAR(skyShare(sky(35, -30, 24.0f)), 0.30860819586017757, 1e-6);
}

TEST(SunDial, PlacesAndDaysAreDrawnAsTheOldDialDrewThem) {
  const glm::dvec2 p = dialPoint(35, 50);
  EXPECT_NEAR(p.x, 0.2549228606004649, 1e-12);
  EXPECT_NEAR(p.y, 0.3640675752395519, 1e-12);
  EXPECT_NEAR(dialAngles(0.3, -0.4, 7).azimuth, 143.13010235415598, 1e-9);
  EXPECT_NEAR(dialAngles(0.3, -0.4, 7).elevation, 45.0, 1e-9);
  EXPECT_EQ(dialAngles(0, 0, 7).azimuth, 7.0);
  EXPECT_EQ(dialAngles(0, 0, 7).elevation, 90.0);
  EXPECT_EQ(dialAngles(2, 0).elevation, kDialLowestDeg);
  Sky clock;
  clock.hour     = 15.0f;
  const auto arc = dayArc(Sun{.azimuthDeg = 35}, clock, 4);
  ASSERT_TRUE(arc);
  ASSERT_EQ(arc->size(), 5u);
  EXPECT_NEAR((*arc)[0].azimuth, -171.82741610366014, 1e-6);
  EXPECT_NEAR((*arc)[0].elevation, -6.0, 1e-6);
  EXPECT_NEAR((*arc)[2].azimuth, -39.70160029560452, 1e-6);
  EXPECT_NEAR((*arc)[4].azimuth, 92.42421551245127, 1e-6);
  EXPECT_FALSE(dayArc(Sun{}, Sky{}));  // no hour, no arc
  EXPECT_EQ(lightFromView(35, 50, std::nullopt), "Three-quarter light from the figure's right, 50° up");
  EXPECT_EQ(lightFromView(170, 5, 10.0), "Back light, 5° up");
  EXPECT_EQ(lightFromView(-100, -3, 0.0), "Side light from the camera's left, 3° under the horizon");
  EXPECT_EQ(lightFromView(0, 85, 0.0), "Overhead, 85° up");
  EXPECT_EQ(wrapAzimuth(190), -170.0);
  EXPECT_EQ(wrapAzimuth(180), 180.0);
  EXPECT_EQ(wrapAzimuth(-180), -180.0);
  EXPECT_EQ(wrapAzimuth(540), 180.0);
  EXPECT_NEAR(*viewAzimuth({0, 1, 3}, {0, 1, 0}), 0.0, 1e-9);
  EXPECT_NEAR(*viewAzimuth({3, 1, 0}, {0, 1, 0}), 90.0, 1e-9);
  EXPECT_FALSE(viewAzimuth({0, 5, 0}, {0, 0, 0}));
}

TEST(Moon, ItsLightAndFaceAreTheOldRenderersMoons) {
  EXPECT_EQ(moon::lightShare(0), moon::kFullShare);
  EXPECT_EQ(moon::lightShare(179.5), 0.0);  // new
  // a quarter's light is about a tenth of a full moon's (Allen)
  EXPECT_NEAR(moon::lightShare(90) / moon::kFullShare, std::pow(10.0, -0.4 * (0.026 * 90 + 4e-9 * std::pow(90.0, 4))), 1e-12);
  EXPECT_NEAR(moon::meanFaceShade(0), 0.5, 1e-12);  // full: cosI = cosE everywhere
  EXPECT_NEAR(moon::meanFaceShade(180), 0.0, 1e-12);
  EXPECT_NEAR(moon::phaseAngle({0, 1, 0}, {0, -1, 0}), 0.0, 1e-9);
  EXPECT_NEAR(moon::earthshineShare(180), moon::kEarthshine, 1e-15);
}

TEST(SkyLight, TheMoonIsTheLightOnceItOutshinesTheTwilight) {
  const SkyLight night = skyLightOf(sky(35, -30, 24.0f));
  EXPECT_TRUE(night.on);
  EXPECT_TRUE(night.lightIsMoon);
  EXPECT_NEAR(night.lightScale, 2.0424709576148806e-6, 1e-10);
  EXPECT_EQ(night.sunScale, 1.0f);
  EXPECT_NEAR(glm::dot(night.toLight, night.toMoon), 1.0f, 1e-6f);
  EXPECT_NEAR(night.secondScale, 0.0f, 1e-6f);  // the sun 30 degrees down gives no twilight
  EXPECT_NEAR(night.nightScale, 1.0f / night.lightScale, 1.0f);
  // by day the sun is the light, at its strength over the atmosphere's
  Surroundings day   = sky(35, 50, std::nullopt);
  day.sun.intensity  = 4.4f;
  const SkyLight lit = skyLightOf(day);
  EXPECT_FALSE(lit.lightIsMoon);
  EXPECT_EQ(lit.lightScale, 1.0f);
  EXPECT_NEAR(lit.sunScale, 2.0f, 1e-6f);
  EXPECT_EQ(lit.nightScale, 0.0f);
  day.sun.on = false;
  EXPECT_EQ(skyLightOf(day).sunScale, 0.0f);
  EXPECT_FALSE(skyLightOf(Surroundings{}).on);
  // the celestial pole stands at the latitude's height, due north (the scene's -Z, azimuth 180)
  const glm::vec3 pole = night.celestial[2];
  EXPECT_NEAR(std::asin(pole.y), kLatitudeDeg * std::numbers::pi / 180.0, 1e-5);
}

TEST(SkyLight, TheExposureFollowsTheSunAndTheClouds) {
  Surroundings dusk = sky(170, 2, std::nullopt);
  dusk.sky.moon     = false;
  EXPECT_NEAR(skyExposure(dusk, 1.0f, {}), 1.5508298732427508, 1e-4);
  // a cloud over the sun takes its share: the exposure gives it back
  const CloudReading clouded{.sky = 0.5f, .sun = 0.1f};
  const double       light = cloudLight(dusk, clouded);
  EXPECT_NEAR(skyExposure(dusk, 1.0f, clouded), 1.5508298732427508 / light, 1e-3);
  dusk.sky.exposureFollowsSun = false;
  EXPECT_EQ(skyExposure(dusk, 0.65f, clouded), 0.65f);
  EXPECT_EQ(cloudLight(Surroundings{}, clouded), 1.0);
}
