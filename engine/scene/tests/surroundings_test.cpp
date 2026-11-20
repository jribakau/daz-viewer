#include "engine/scene/surroundings.hpp"

#include "engine/scene/math.hpp"

#include <gtest/gtest.h>

#include <cmath>

using namespace fv::scene;

namespace {
void expectNear(const glm::vec3& actual, const glm::vec3& expected, float tolerance) {
  EXPECT_NEAR(actual.x, expected.x, tolerance);
  EXPECT_NEAR(actual.y, expected.y, tolerance);
  EXPECT_NEAR(actual.z, expected.z, tolerance);
}
}  // namespace

TEST(Surroundings, SrgbColoursDecodeAsTheAppsLinearColorDoes) {
  expectNear(linearFromSrgb(0x00ff80), {0.0f, 1.0f, 0.21586050f}, 1e-6f);
  expectNear(Ground{}.color, glm::vec3(0.20155625f), 1e-6f);  // #7c7c7c
  EXPECT_NEAR(Sun{}.color.y, 0.90466117f, 1e-6f);             // #fff4e6's green
}

TEST(Surroundings, TheSunPointsByItsAzimuthFromZTowardXAndItsElevation) {
  expectNear(Sun{.azimuthDeg = 0.0f, .elevationDeg = 0.0f}.direction(), {0, 0, 1}, 1e-6f);
  expectNear(Sun{.azimuthDeg = 90.0f, .elevationDeg = 0.0f}.direction(), {1, 0, 0}, 1e-6f);
  expectNear(Sun{.azimuthDeg = 35.0f, .elevationDeg = 90.0f}.direction(), {0, 1, 0}, 1e-6f);
  const glm::vec3 d = Sun{}.direction();  // the app's default: 35 degrees round, 50 up
  EXPECT_NEAR(glm::length(d), 1.0f, 1e-6f);
  EXPECT_NEAR(d.y, std::sin(50.0f * kDegree), 1e-6f);
}

TEST(Surroundings, TheSunsSoftnessIsTheSizeOfItsDisk) {
  EXPECT_NEAR(Sun{}.halfAngle(), 10.0f * kDegree, 1e-6f);  // the app's default: a 20 degree disk
  EXPECT_NEAR(Sun{.softness = 1.0f}.halfAngle(), 0.075f * kDegree, 1e-9f);
  EXPECT_EQ(Sun{.softness = 0.0f}.halfAngle(), 0.0f);  // a point
  EXPECT_EQ(Sun{.softness = -1.0f}.halfAngle(), 0.0f);
  EXPECT_NEAR(Sun{.softness = 4800.0f}.halfAngle(), 15.0f * kDegree, 1e-6f);  // the softest: a 30 degree disk
}
