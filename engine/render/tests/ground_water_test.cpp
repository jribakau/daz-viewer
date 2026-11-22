// The ground's water (shaders/ground_water.h, water_optics.h; the old renderer's ground.h.slang and
// water_optics.h.slang): a wet floor's darkening, the water's reflectance and what it lets through, the
// waves the rays meet, the field's share of the floor it wets, and the caustics' light
#include "engine/render/shaders/ground_water.h"

#include <gtest/gtest.h>

#include <cmath>

using namespace fv::render::shaderio;

TEST(GroundWater, WetGroundDarkensAsLeknerAndDorfSay) {
  // 20% grey goes to 12.5% (the old renderer's)
  EXPECT_NEAR(groundWetAlbedo(float3(0.2f)).x, 0.125f, 0.002f);
  // never brighter than dry, near white too
  for(const float a : {0.0f, 0.05f, 0.5f, 0.9f, 1.0f})
    EXPECT_LE(groundWetAlbedo(float3(a)).x, a) << a;
}

TEST(GroundWater, ABodyOfWaterReflectsAsTheOpenSea) {
  // deep water over any floor: about 0.066 in the red and green, 0.096 in the blue (the old renderer's)
  const float3 sea = groundWaterAlbedo(float3(0.2f), 100.0f);
  EXPECT_NEAR(sea.x, 0.066f, 0.003f);
  EXPECT_NEAR(sea.y, 0.066f, 0.004f);
  EXPECT_NEAR(sea.z, 0.096f, 0.01f);
  // shallow water over white sand: the sand's light comes back, bluer than it went in
  const float3 lagoon = groundWaterAlbedo(float3(0.9f), 2.0f);
  EXPECT_GT(lagoon.z, lagoon.x);
  EXPECT_GT(lagoon.y, sea.y);
}

TEST(GroundWater, ItsSurfaceReflectsByFresnel) {
  EXPECT_NEAR(groundWaterFresnel(1.0f), std::pow((kWaterIor - 1.0f) / (kWaterIor + 1.0f), 2.0f), 1e-5f);  // 2% head on
  EXPECT_NEAR(groundWaterFresnel(0.0f), 1.0f, 1e-5f);  // all of it grazing
  EXPECT_GT(groundWaterFresnel(0.2f), groundWaterFresnel(0.8f));
}

TEST(GroundWater, ARayMeetsTheWavesWhereTheyStand) {
  const GroundMotion still = groundMotion(0.0f, 0.52f);
  const float        level = 0.5f, waves = 1.0f;
  for(const float x : {0.0f, 0.7f, 2.3f}) {
    const float3              origin(x, 3.0f, -1.2f);
    const float3              down(0.0f, -1.0f, 0.0f);
    const GroundWaterCrossing c = groundWaterCrossing(still, origin, down, 10.0f, level, waves);
    ASSERT_GE(c.t, 0.0f);
    EXPECT_TRUE(c.fromAbove);
    const float surface = level + groundWavesAt(still, float2(x, -1.2f), 0.0f, waves).height;
    EXPECT_NEAR(origin.y - c.t, surface, 1e-4f);
    EXPECT_LE(std::abs(surface - level), groundWaveBound(waves));
  }
  // from below, up through it; and one that ends short of it meets nothing
  const GroundWaterCrossing up =
      groundWaterCrossing(still, float3(0.0f, 0.0f, 0.0f), float3(0.0f, 1.0f, 0.0f), 10.0f, level, waves);
  ASSERT_GE(up.t, 0.0f);
  EXPECT_FALSE(up.fromAbove);
  EXPECT_LT(groundWaterCrossing(still, float3(0.0f, 3.0f, 0.0f), float3(0.0f, -1.0f, 0.0f), 1.0f, level, waves).t, 0.0f);
  // shallow water's waves are held so a trough stays a fifth of the depth off the floor
  EXPECT_LE(groundWaveBound(groundWaterWaves(1.0f, 0.05f)), 0.8f * 0.05f + 1e-6f);
}

TEST(GroundWater, AShadowRayThroughItKeepsWhatTheWaterLeaves) {
  const GroundMotion still = groundMotion(0.0f, 0.52f);
  const float        level = 1.0f;
  // straight up from half a metre under still water: through the surface's share, the water's absorption
  const float3 through =
      groundWaterShadowTransmittance(still, float3(0.0f, 0.5f, 0.0f), float3(0.0f, 1.0f, 0.0f), 1e30f, level, 0.0f, 0.0f);
  const float share = 1.0f - groundWaterFresnel(1.0f);
  EXPECT_NEAR(through.x, share * std::exp(-kWaterExtinction.x * 0.5f), 1e-4f);
  EXPECT_NEAR(through.z, share * std::exp(-kWaterExtinction.z * 0.5f), 1e-4f);
  EXPECT_LT(through.x, through.z);  // the red goes first
  // over every crest going up: all of it
  EXPECT_EQ(groundWaterShadowTransmittance(still, float3(0.0f, 5.0f, 0.0f), float3(0.0f, 1.0f, 0.0f), 1e30f, level, 1.0f, 1.0f),
            float3(1.0f));
}

TEST(GroundWater, TheCausticsKeepTheLightThatCameIn) {
  const GroundMotion still = groundMotion(0.0f, 0.52f);
  const float3       sun   = glm::normalize(float3(0.2f, 1.0f, 0.1f));
  EXPECT_EQ(groundWaterCaustic(still, float3(0.0f), sun, 1.0f, 0.0f, 0.0f), 1.0f);  // still water: as it came
  // over the floor a metre down at Waves and Ripples 1, on average as much as came in, bright under the crests
  double sum = 0.0, most = 0.0;
  int    n = 0;
  for(int i = 0; i < 60; ++i)
    for(int k = 0; k < 60; ++k, ++n) {
      const float f = groundWaterCaustic(still, float3(0.05f * float(i), 0.0f, 0.05f * float(k)), sun, 1.0f, 1.0f, 1.0f);
      sum += f;
      most = std::max(most, double(f));
    }
  EXPECT_NEAR(sum / n, 1.0, 0.15);
  EXPECT_GT(most, 1.2);
  EXPECT_LE(most, kGroundCausticMost + 1e-3);
}

TEST(GroundWater, TheFieldWetsTheShareOfTheFloorItSays) {
  const GroundMotion still = groundMotion(0.0f, 0.52f);
  // damp all over by half the amount; puddles a share of what is past 0.3, over the 0.7 after it
  const auto shares = [&](float amount) {
    double damp = 0.0, puddle = 0.0;
    int    n = 0;
    for(int i = 0; i < 120; ++i)
      for(int k = 0; k < 120; ++k, ++n) {
        const GroundWater w = groundWaterAt(still, float2(0.11f * float(i), 0.13f * float(k)), 0.0f, amount, 0.0f);
        damp += w.damp;
        puddle += w.puddle;
      }
    return std::pair(damp / n, puddle / n);
  };
  const auto [damp, dry] = shares(0.2f);
  EXPECT_NEAR(damp, 0.4, 0.12);
  EXPECT_EQ(dry, 0.0);  // no puddles under 0.3
  const auto [all, half] = shares(0.65f);
  EXPECT_NEAR(all, 1.0, 0.05);
  EXPECT_NEAR(half, 0.5, 0.15);
  EXPECT_EQ(groundWaterAt(still, float2(0.0f), 0.0f, 0.0f, 1.0f).damp, 0.0f);
}
