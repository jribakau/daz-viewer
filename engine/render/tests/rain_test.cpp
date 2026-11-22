// Rain in the air (shaders/rain.h, render/rain_cells.hpp; the old renderer's rain.h.slang and rain_cells):
// Marshall and Palmer's drops at Atlas's speeds giving back the rate, where it lands, its rings, and the cells
// a frame draws
#include "engine/render/rain_cells.hpp"
#include "engine/render/shaders/rain.h"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace fv::render;
using namespace fv::render::shaderio;

TEST(Rain, TheDropsGiveBackTheRateWithinAFifth) {
  // the water flux of N(D) dD drops a cubic metre at V(D) m/s, each pi/6 D^3, in mm/h
  for(const float rate : {1.0f, 2.5f, 7.5f, 20.0f, 50.0f}) {
    const float  slope = rainSlope(rate);
    double       flux  = 0.0;
    const double dD    = 0.001;
    for(double D = dD * 0.5; D < 8.0; D += dD) {
      const double n = kRainN0 * std::exp(-slope * D);                        // per m^3 per mm
      const double v = rainFallSpeed(float(D));                               // m/s
      flux += n * v * std::numbers::pi / 6.0 * std::pow(D * 1e-3, 3.0) * dD;  // m^3 of water a m^2 a second
    }
    const double mmPerHour = flux * 1e3 * 3600.0;
    EXPECT_NEAR(mmPerHour / rate, 1.0, 0.2) << rate;
  }
}

TEST(Rain, DropsFallAtTheirSizesSpeeds) {
  EXPECT_NEAR(rainFallSpeed(1.0f), 4.0f, 0.05f);   // Atlas: 4 m/s at a millimetre
  EXPECT_NEAR(rainFallSpeed(3.0f), 7.95f, 0.05f);  // 8 at three
  EXPECT_LT(rainFallSpeed(6.0f), 9.65f);
  // their sizes from half a millimetre, the largest cut at six
  EXPECT_FLOAT_EQ(rainDropDiameter(5.0f, 0.0f), kRainMinDiameter);
  EXPECT_FLOAT_EQ(rainDropDiameter(5.0f, 0.99999994f), kRainMaxDiameter);
  // harder rain has more drops
  EXPECT_GT(rainDropsPerCubicMetre(50.0f, kRainMinDiameter), rainDropsPerCubicMetre(1.0f, kRainMinDiameter));
}

TEST(Rain, WhereItLandsItWetsAndPuddles) {
  EXPECT_NEAR(rainWetness(1.0f), 1.0f - std::exp(-1.0f), 1e-6f);  // a drizzle 0.6
  EXPECT_EQ(rainWetness(0.0f), 0.0f);
  EXPECT_EQ(rainPuddleShare(0.5f), 0.0f);  // none in a drizzle
  EXPECT_EQ(rainPuddleShare(5.5f), 0.5f);
  EXPECT_EQ(rainPuddleShare(40.0f), 1.0f);  // all flat ground can hold from 10
  // a roof takes it, a wall half, an underside none; a face into the wind more
  const float2 calm(0.0f), windy = rainShear(float2(5.0f, 0.0f));
  EXPECT_EQ(rainFacing(float3(0.0f, 1.0f, 0.0f), calm), 1.0f);
  EXPECT_FLOAT_EQ(rainFacing(float3(1.0f, 0.0f, 0.0f), calm), 0.5f);
  EXPECT_EQ(rainFacing(float3(0.0f, -1.0f, 0.0f), calm), 0.0f);
  EXPECT_GT(rainFacing(float3(-1.0f, 0.0f, 0.0f), windy), rainFacing(float3(1.0f, 0.0f, 0.0f), windy));  // the wind blows toward +x
  EXPECT_TRUE(rainSheltered(float3(0.0f), float3(0.0f, 1.0f, 0.0f), 2.0f));  // under a roof two metres up
  EXPECT_FALSE(rainSheltered(float3(0.0f), float3(0.0f, 1.0f, 0.0f), kRainShelterOpen));
}

TEST(Rain, ADropIsWhereItsCellAndTheClockPutIt) {
  const int3   cell(3, 1, -2);
  const float2 shear   = rainShear(float2(2.0f, 0.0f));
  int          present = 0;
  for(uint32_t slot = 0; slot < 4000; ++slot) {
    const RainDrop d = rainDropAt(cell, slot, 1.0f, shear, 1.5f, 0.25f, 1u, 5.0f);
    present += d.present;
    // within its cell, sheared along its height
    EXPECT_GE(d.position.y, 1.0f);
    EXPECT_LT(d.position.y, 2.0f);
    EXPECT_GE(d.position.x - shear.x * d.position.y, 3.0f - 1e-4f);
    EXPECT_LT(d.position.x - shear.x * d.position.y, 4.0f + 1e-4f);
    // the same drop the same, a frame later lower down (or come in again at the top)
    const RainDrop later = rainDropAt(cell, slot, 1.0f, shear, 1.51f, 0.25f, 1u, 5.0f);
    EXPECT_EQ(later.diameter, d.diameter);
  }
  EXPECT_NEAR(present / 4000.0, 0.25, 0.03);
  // the shelter map's texel under a point, none off it
  EXPECT_GE(rainShelterTexel(float3(0.0f), float2(0.0f), float2(0.0f)), 0);
  EXPECT_EQ(rainShelterTexel(float3(100.0f, 0.0f, 0.0f), float2(0.0f), float2(0.0f)), -1);
}

TEST(Rain, ItsRingsOnStandingWaterComeWithTheRate) {
  float most = 0.0f;
  for(int i = 0; i < 200; ++i) {
    const float3 rings = rainRingsAt(float2(0.013f * float(i), 0.007f * float(i)), 0.0f, 20.0f, 3.7f);
    most               = std::max(most, std::sqrt(rings.x * rings.x + rings.y * rings.y));
  }
  EXPECT_GT(most, 0.0f);
  EXPECT_LE(most, kRainRingSlope * float(kRainRingLayers) * 9.0f);
  EXPECT_EQ(rainRingsAt(float2(0.0f), 0.0f, 0.0f, 1.0f), float3(0.0f));
  // a wide footprint averages them into the roughness
  EXPECT_LT(std::abs(rainRingsAt(float2(0.3f, 0.2f), 1.0f, 20.0f, 3.7f).x), 1e-6f);
}

TEST(Rain, AFrameDrawsTheCellsTheViewSees) {
  // a camera at 1.6 m looking down -z, a 60 degree field
  const fv::scene::RayFrame     ray{.eye     = glm::vec3(0.0f, 1.6f, 0.0f),
                                    .forward = glm::vec3(0.0f, 0.0f, -1.0f),
                                    .right   = glm::vec3(0.577f, 0.0f, 0.0f),
                                    .up      = glm::vec3(0.0f, 0.577f, 0.0f)};
  const std::vector<glm::ivec4> cells = rainCells(ray, glm::vec2(0.0f), 1.0f, 15.0f, 100000);
  ASSERT_FALSE(cells.empty());
  for(const glm::ivec4& c : cells) {
    // in front, within reach
    EXPECT_LE(c.z, 1);
    const glm::vec3 nearest = glm::clamp(ray.eye, glm::vec3(c.x, c.y, c.z), glm::vec3(c.x + 1, c.y + 1, c.z + 1));
    EXPECT_LE(glm::distance(nearest, ray.eye), 15.0f + 1e-4f);
  }
  // nothing behind the eye
  for(const glm::ivec4& c : cells)
    EXPECT_FALSE(c.z > 1);
  // at most the limit, the nearest kept
  const std::vector<glm::ivec4> few = rainCells(ray, glm::vec2(0.0f), 1.0f, 15.0f, 10);
  EXPECT_EQ(few.size(), 10u);
  for(const glm::ivec4& c : few)
    EXPECT_LE(glm::distance(glm::clamp(ray.eye, glm::vec3(c), glm::vec3(c) + 1.0f), ray.eye), 2.5f);
}
