// The Camera tab's line under Follow the sky (app/sky_controls.cpp's skyMeterHint): what the physical sky's
// metering adds to the Exposure slider, as the old app's ExposurePanel said it
#include "app/sky_controls.hpp"

#include "engine/scene/sky_light.hpp"
#include "engine/scene/sun_path.hpp"

#include <gtest/gtest.h>

#include <cmath>

using fv::app::skyMeterHint;
using fv::scene::CloudReading;
using fv::scene::Surroundings;

namespace {
Surroundings skyAt(float elevationDeg, float azimuthDeg) {
  Surroundings s;
  s.environment.source     = fv::scene::Environment::Source::Sky;
  s.sky.exposureFollowsSun = true;
  s.sun.elevationDeg       = elevationDeg;
  s.sun.azimuthDeg         = azimuthDeg;
  return s;
}
// `stops` as the old app's `signed` wrote it: its sign (a minus sign), then a tenth
QString told(double stops) {
  return QStringLiteral("%1%2").arg(stops >= 0.0 ? QStringLiteral("+") : QString(QChar(0x2212))).arg(std::abs(stops), 0, 'f', 1);
}
}  // namespace

TEST(SkyMeterHint, SaysNothingWhereTheMeteringAddsNothing) {
  // another environment, the exposure not following, or a clear noon: nothing to tell
  Surroundings studio       = skyAt(5.0f, 0.0f);
  studio.environment.source = fv::scene::Environment::Source::Studio;
  EXPECT_TRUE(skyMeterHint(studio, {}).isEmpty());
  Surroundings still           = skyAt(5.0f, 0.0f);
  still.sky.exposureFollowsSun = false;
  EXPECT_TRUE(skyMeterHint(still, {.sky = 0.5f, .sun = 0.2f}).isEmpty());
  EXPECT_TRUE(skyMeterHint(skyAt(60.0f, 0.0f), {}).isEmpty());
}

TEST(SkyMeterHint, TellsTheStopsForTheSunsHeightTheSkyBehindAndTheClouds) {
  // a low sun in front of the figure: the stops for its height alone
  const Surroundings        low   = skyAt(4.0f, 0.0f);
  const fv::scene::SkyMeter front = fv::scene::skyMeter(low);
  ASSERT_GT(std::log2(front.k), 0.05);
  EXPECT_EQ(skyMeterHint(low, {}), told(std::log2(front.k)) + " stops for the sun's height.");

  // behind the figure at sunset: some held back so the glow behind keeps its colour
  const Surroundings        sunset = skyAt(1.0f, 180.0f);
  const fv::scene::SkyMeter behind = fv::scene::skyMeter(sunset);
  ASSERT_LT(behind.k, behind.figure * 0.97);
  EXPECT_EQ(skyMeterHint(sunset, {}), QStringLiteral("%1 stops for the sun's height, %2 held back for the bright sky behind.")
                                          .arg(told(std::log2(behind.k)))
                                          .arg(std::log2(behind.figure / behind.k), 0, 'f', 1));

  // and the clouds over it, as the renderer measured them: what they take, given back
  const CloudReading clouded{.sky = 0.6f, .sun = 0.3f};
  const double       cloudStops = -std::log2(fv::scene::cloudLight(low, clouded));
  ASSERT_GT(cloudStops, 0.05);
  EXPECT_EQ(skyMeterHint(low, clouded),
            told(std::log2(front.k)) + " stops for the sun's height; " + told(cloudStops) + " for the clouds.");

  // the clouds alone at noon, the sun off as in a shade
  const Surroundings noon = skyAt(60.0f, 0.0f);
  EXPECT_EQ(skyMeterHint(noon, clouded), told(-std::log2(fv::scene::cloudLight(noon, clouded))) + " stops for the clouds.");
  Surroundings shade = skyAt(30.0f, 0.0f);
  shade.sun.on       = false;
  EXPECT_TRUE(skyMeterHint(shade, {}).contains("stops for the shade"));
}
