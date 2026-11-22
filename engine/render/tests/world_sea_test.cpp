// A planet's sea (shaders/world_sea.h) compiled as C++: the old renderer's test_ground.cpp's sea tests,
// against the same numbers. Heights keep their precision by the top of the sphere, a ray meets the
// surface where it is, the waves are a plane's laid on the sphere, a shadow ray keeps what the surface
// lets through and the water doesn't take, the surface's caustics move the light about without adding to
// it, the water scatters forward and blue, and a lake is the sea standing higher.

#include "engine/render/shaders/world_sea.h"

#include <glm/glm.hpp>
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

using namespace fv::render::shaderio;
using glm::dvec3;

std::vector<float2> floorPoints(int count) {
  std::vector<float2> points;
  uint32_t            state = 12345u;
  const auto          next  = [&state]() {
    state = state * 747796405u + 2891336453u;
    return float(state >> 8) / 16777216.0f;
  };
  for(int i = 0; i < count; ++i) {
    const float x = next(), z = next();
    points.push_back(float2(x * 200.0f - 100.0f, z * 200.0f - 100.0f));
  }
  return points;
}

float3 slanted(float elevation, float azimuth, bool down) {
  return float3(std::cos(elevation) * std::cos(azimuth), (down ? -1.0f : 1.0f) * std::sin(elevation),
                std::cos(elevation) * std::sin(azimuth));
}

Sea seaOf(float waves = 1.0f, float ripples = 1.0f, float radius = 20000.0f) {
  Sea sea;
  sea.top     = float3(0.0f, -12.2f, 0.0f);
  sea.radius  = radius;
  sea.waves   = waves;
  sea.ripples = ripples;
  return sea;
}

// A place on the sea's sphere, with the plane that touches it there: `x`, `up` and `z` in the world
struct Spot {
  float3 at, x, up, z;
  float3 world(float3 local) const { return at + x * local.x + up * local.y + z * local.z; }
  float3 turned(float3 local) const { return x * local.x + up * local.y + z * local.z; }
};

Spot spotOn(const Sea& sea, float3 direction) {
  Spot s;
  s.up = glm::normalize(direction);
  s.x  = glm::normalize(glm::cross(std::abs(s.up.y) < 0.9f ? float3(0, 1, 0) : float3(1, 0, 0), s.up));
  s.z  = glm::cross(s.up, s.x);
  // (in doubles: the centre is 20 km off, where a float is good to two millimetres)
  s.at = float3(dvec3(sea.top) + (dvec3(s.up) - dvec3(0.0, 1.0, 0.0)) * double(sea.radius));
  return s;
}

// A point's height over the sea, in doubles from the centre
double heightOver(const Sea& sea, float3 p) {
  const dvec3 centre = dvec3(sea.top) - dvec3(0.0, double(sea.radius), 0.0);
  return glm::length(dvec3(p) - centre) - double(sea.radius);
}

GpuWorld worldOf() {
  GpuWorld w{};
  w.seaTop = float4(0.0f, -12.0f, 0.0f, 20000.0f);
  w.sea    = float4(0.6f, 0.5f, 0.0f, kNoWorldWater);
  return w;
}

}  // namespace

// By the top of the sea, where the scene is, a height over it is good to a micrometre: taken from the
// centre, 20 km off, it would be good to two millimetres, more than a ray's offset from a surface
TEST(WorldSea, HeightsKeepTheirPrecisionByTheTop) {
  const Sea sea = seaOf();
  for(const float3& p : {float3(3.0f, -12.199f, 4.0f), float3(-40.0f, -12.3f, 15.0f), float3(0.2f, -11.0f, -0.7f),
                         float3(120.0f, 3.0f, -80.0f)}) {
    EXPECT_NEAR(seaHeight(sea, p), heightOver(sea, p), 2e-6) << p.x;
    EXPECT_EQ(seaUnder(sea, p), heightOver(sea, p) < 0.0) << p.x;
    EXPECT_NEAR(glm::dot(seaUp(sea, p), float3(0, 1, 0)), 1.0f, 1e-4f);
  }
  for(const float3& d : {float3(1, 0, 0), float3(0, -1, 0), float3(0.5f, 0.3f, -0.8f)}) {
    const Spot spot = spotOn(sea, d);
    EXPECT_NEAR(seaHeight(sea, spot.world(float3(5.0f, 1.5f, -3.0f))), heightOver(sea, spot.world(float3(5.0f, 1.5f, -3.0f))), 0.02)
        << d.x;
    EXPECT_NEAR(glm::dot(seaUp(sea, spot.at), spot.up), 1.0f, 1e-5f);
  }
}

// Round the top the sea's waves are the plane's own, the swell kSeaSwellScale times as long; everywhere
// they lie in the sphere's surface, and what a footprint covers of them is roughness
TEST(WorldSea, ItsWavesAreThePlanesLaidOnTheSphere) {
  const Sea sea = seaOf();
  for(const float2& p : floorPoints(2000)) {
    const float3   pos     = float3(p.x, sea.top.y, p.y);
    const SeaWaves w       = seaWavesAt(sea, pos, 0.0f, 1.0f, 0.0f, 1.0f);
    const SeaSlope flat    = seaSwellAt(p / kSeaSwellScale, 0.0f, 1.0f, kSeaSwellTime);
    const SeaSlope ripples = seaRipplesAt(p, 0.0f, 1.0f);
    EXPECT_NEAR(w.slope.x, flat.slope.x + ripples.slope.x, 2e-4f);
    EXPECT_NEAR(w.slope.z, flat.slope.y + ripples.slope.y, 2e-4f);
    const SeaSurface surface = seaSurfaceAt(sea, pos, 0.0f);
    EXPECT_NEAR(surface.up.x / surface.up.y, p.x / sea.radius - w.slope.x, 2e-4f);
    EXPECT_NEAR(surface.up.z / surface.up.y, p.y / sea.radius - w.slope.z, 2e-4f);
  }
  uint32_t   state = 5u;
  const auto next  = [&state]() {
    state = state * 747796405u + 2891336453u;
    return float(state >> 8) / 16777216.0f;
  };
  double steep = 0.0;
  for(int i = 0; i < 20000; ++i) {
    const float3 d = glm::normalize(float3(next() * 2.0f - 1.0f, next() * 2.0f - 1.0f, next() * 2.0f - 1.0f) + float3(1e-3f));
    const Spot     spot = spotOn(sea, d);
    const SeaWaves w    = seaWavesAt(sea, spot.at, 0.0f, 1.0f, 0.0f, 1.0f);
    EXPECT_NEAR(glm::dot(w.slope, spot.up), 0.0f, 1e-4f) << i;
    EXPECT_LT(glm::length(w.slope), 0.6f) << i;
    EXPECT_EQ(w.variance, 0.0f);
    steep += double(glm::dot(w.slope, w.slope));
    const SeaWaves far = seaWavesAt(sea, spot.at, 100.0f, 1.0f, 100.0f, 1.0f);
    EXPECT_LT(glm::length(far.slope), 1e-6f);
    EXPECT_GT(far.variance, 0.001f);
    EXPECT_NEAR(glm::dot(seaSurfaceAt(sea, spot.at, 100.0f).up, spot.up), 1.0f, 1e-5f);
  }
  EXPECT_GT(std::sqrt(0.5 * steep / 20000.0), 0.03);
  EXPECT_LT(std::sqrt(0.5 * steep / 20000.0), 0.09);
  // a still sea is the sphere
  const SeaWaves still = seaWavesAt(sea, float3(1.0f, sea.top.y, 2.0f), 0.0f, 0.0f, 0.0f, 0.0f);
  EXPECT_EQ(still.slope.x, 0.0f);
  EXPECT_EQ(still.variance, 0.0f);
}

// A ray meets the sea where its sphere is, from over it and from under it: by the top and round the planet
TEST(WorldSea, ARayMeetsTheSurfaceWhereItIs) {
  const Sea  sea   = seaOf();
  uint32_t   state = 99u;
  const auto next  = [&state]() {
    state = state * 747796405u + 2891336453u;
    return float(state >> 8) / 16777216.0f;
  };
  int place = 0;
  for(const float3& d : {float3(0, 1, 0), float3(1, 0, 0), float3(0.5f, 0.3f, -0.8f), float3(-0.6f, -0.7f, 0.4f)}) {
    const Spot  spot = spotOn(sea, d);
    const float fine = place == 0 ? 2e-5f : 0.02f;
    for(int i = 0; i < 500; ++i) {
      const bool   down      = (i & 1) == 0;
      const float  elevation = 0.02f + next() * 1.55f;
      const float3 direction = spot.turned(slanted(elevation, next() * 6.2831853f, down));
      const float3 origin    = spot.world(
          float3(next() * 20.0f - 10.0f, down ? 0.3f + 2.0f * next() : -0.05f - 0.5f * next(), next() * 20.0f - 10.0f));
      const SeaCrossing c = seaCrossing(sea, origin, direction, 1e30f);
      ASSERT_GT(c.t, 0.0f) << place << " " << i;
      EXPECT_EQ(c.fromAbove, down) << place << " " << i;
      EXPECT_EQ(c.under, !down) << place << " " << i;
      EXPECT_LT(std::abs(heightOver(sea, origin + direction * c.t)), double(fine) + 1e-6 * double(c.t)) << place << " " << i;
      EXPECT_LT(seaCrossing(sea, origin, direction, 0.5f * c.t).t, 0.0f) << place << " " << i;
      if(down)
        EXPECT_LT(seaCrossing(sea, origin, -direction, 1e30f).t, 0.0f) << place << " " << i;
    }
    place++;
  }
  // from orbit a ray straight down meets it at its height over it; one past the edge meets nothing
  const SeaCrossing fromOrbit = seaCrossing(sea, sea.top + float3(0, 5000.0f, 0), float3(0, -1, 0), 1e30f);
  EXPECT_NEAR(fromOrbit.t, 5000.0f, 0.01f);
  const float3 out = sea.top + float3(0, -sea.radius, 30000.0f);
  EXPECT_GT(seaCrossing(sea, out, glm::normalize(float3(25000.0f, 0, -30000.0f)), 1e30f).t, 10000.0f);
  EXPECT_LT(seaCrossing(sea, out, glm::normalize(float3(28000.0f, 0, -30000.0f)), 1e30f).t, 0.0f);
  // from 300 m down, up to the surface
  const SeaCrossing up = seaCrossing(sea, sea.top + float3(7.0f, -300.0f, 2.0f), float3(0, 1, 0), 1e30f);
  EXPECT_NEAR(up.t, 300.0f, 0.01f);
  EXPECT_TRUE(up.under);
}

// The water's surface reflects as a dielectric of water's index: 2% head on, all of it past the critical
// angle from under it
TEST(WorldSea, ItsSurfaceReflectsAsWaterDoes) {
  EXPECT_NEAR(waterFresnel(1.0f, 1.0f, kWaterIor), 0.02006f, 2e-4f);
  EXPECT_NEAR(waterFresnel(1.0f, kWaterIor, 1.0f), waterFresnel(1.0f, 1.0f, kWaterIor), 1e-6f);
  EXPECT_GT(waterFresnel(0.05f, 1.0f, kWaterIor), 0.6f);
  // from under it, past asin(1 / 1.33) off the normal (48.75 degrees): wholly reflected
  EXPECT_EQ(waterFresnel(std::cos(0.9f), kWaterIor, 1.0f), 1.0f);
  EXPECT_LT(waterFresnel(std::cos(0.8f), kWaterIor, 1.0f), 1.0f);
}

// A shadow ray keeps what the surface lets through and the sea does not take, along the part of it under
// the surface, with the caustic there
TEST(WorldSea, AShadowRayThroughIt) {
  const Sea   sea     = seaOf(0.4f, 0.0f);
  const float through = 1.0f - waterFresnel(1.0f, 1.0f, kWaterIor);
  float       fine    = 1e-4f;
  const auto  near3   = [&fine](float3 a, float3 b) {
    EXPECT_NEAR(a.x, b.x, fine);
    EXPECT_NEAR(a.y, b.y, fine);
    EXPECT_NEAR(a.z, b.z, fine);
  };
  for(const float3& d : {float3(0, 1, 0), float3(0, -1, 0)}) {
    const Spot spot    = spotOn(sea, d);
    fine               = d.y > 0.0f ? 1e-4f : 5e-3f;
    const float3 under = spot.world(float3(0, -0.5f, 0));
    const float  focus = seaCaustic(sea, under, spot.up);
    near3(seaShadowTransmittance(sea, under, spot.up, 1e32f), through * focus * glm::exp(-0.5f * kSeaExtinction));
    near3(seaShadowTransmittance(sea, spot.world(float3(0, 2, 0)), -spot.up, 2.5f), through * glm::exp(-0.5f * kSeaExtinction));
    near3(seaShadowTransmittance(sea, spot.world(float3(0, 2, 0)), spot.up, 1e32f), float3(1.0f));
    near3(seaShadowTransmittance(sea, spot.world(float3(0, 2, 0)), -spot.up, 0.5f), float3(1.0f));
    near3(seaShadowTransmittance(sea, under, -spot.up, 0.25f), glm::exp(-0.25f * kSeaExtinction));
  }
  // red goes first
  const float3 deep = seaShadowTransmittance(sea, sea.top + float3(0, -3.0f, 0), float3(0, 1, 0), 1e32f);
  EXPECT_LT(deep.x, deep.y);
  EXPECT_LT(deep.y, deep.z);
  // light that grazes the surface is mostly reflected off it; light straight down goes in
  const float3 low = seaShadowTransmittance(sea, sea.top + float3(0, 1.0f, 0), glm::normalize(float3(1, -0.1f, 0)), 12.0f);
  const float3 steep = seaShadowTransmittance(sea, sea.top + float3(0, 1.0f, 0), float3(0, -1, 0), 1.5f);
  EXPECT_LT(low.z, 0.6f);
  EXPECT_GT(low.z, 0.2f);
  EXPECT_GT(steep.z, 0.95f);
}

// Still water focuses nothing; the sea's ripples and swell make bands of light on its floor that move the
// light about without adding to it; so deep that the water has spread it all, there are none
TEST(WorldSea, ItsSurfaceFocusesTheSunIntoCaustics) {
  EXPECT_EQ(seaCaustic(seaOf(0.0f, 0.0f), float3(0.3f, -13.0f, 0.7f), float3(0, 1, 0)), 1.0f);
  const Sea sea = seaOf(0.5f, 0.3f);
  for(const float3& d : {float3(0, 1, 0), float3(0.5f, 0.3f, -0.8f)}) {
    const Spot spot = spotOn(sea, d);
    for(const float3& sun : {float3(0, 1, 0), float3(0.6f, 0.7f, 0.2f)})
      for(const float depth : {0.5f, 2.0f, 6.0f}) {
        const int n    = 120;
        double    mean = 0, lowest = 1e9, highest = 0;
        for(int i = 0; i < n; ++i)
          for(int j = 0; j < n; ++j) {
            const float3 p =
                spot.world(float3(16.0f * (float(i) + 0.37f) / float(n), -depth, 16.0f * (float(j) + 0.61f) / float(n)));
            const float c = seaCaustic(sea, p, spot.turned(glm::normalize(sun)));
            mean += c;
            lowest  = std::min(lowest, double(c));
            highest = std::max(highest, double(c));
          }
        mean /= double(n) * double(n);
        EXPECT_NEAR(mean, 1.0, 0.06) << depth << " " << d.x << " " << sun.x;
        EXPECT_LE(highest, kGroundCausticMost + 1e-4) << depth;
        EXPECT_GT(lowest, 0.2) << depth;
        if(depth <= 2.0f)
          EXPECT_GT(highest - lowest, 0.1) << depth;
      }
  }
  EXPECT_EQ(seaCaustic(sea, sea.top + float3(1.0f, -2000.0f, 3.0f), float3(0, 1, 0)), 1.0f);
}

// The sea's particles send on all the light they scatter, most of it forward; deep water sends back the
// open sea's blue
TEST(WorldSea, ItsWaterScattersForward) {
  double    total = 0.0;
  const int n     = 20000;
  for(int i = 0; i < n; ++i) {
    const float c = -1.0f + 2.0f * (float(i) + 0.5f) / float(n);
    total += seaParticlePhase(c) * 2.0 * 3.14159265 * (2.0 / n);
  }
  EXPECT_NEAR(total, 1.0, 5e-3);
  EXPECT_GT(seaScattered(1.0f).y, 50.0f * seaScattered(0.0f).y);
  EXPECT_GT(seaScattered(-1.0f).z, seaScattered(-1.0f).x);
  const float3 sent = float(3.14159265) * seaScattered(-1.0f) / (2.0f * kSeaExtinction);
  EXPECT_GT(sent.z, 0.025f);
  EXPECT_LT(sent.z, 0.05f);
  EXPECT_GT(sent.z, 3.0f * sent.y);
}

// A lake is the sea's sphere standing higher, calmer; its mesh is the water's surface from the other side
// of it only (worldInlandHit)
TEST(WorldSea, InlandWaterIsTheSeaStandingHigher) {
  const GpuWorld frame = worldOf();
  ASSERT_TRUE(worldHasSea(frame));
  EXPECT_FALSE(worldHasSea(GpuWorld{}));
  const Sea sea = worldSeaAt(frame, 0.0f), lake = worldSeaAt(frame, 50.0f);
  EXPECT_FLOAT_EQ(lake.radius, 20050.0f);
  EXPECT_FLOAT_EQ(lake.top.y, 38.0f);
  EXPECT_FLOAT_EQ(lake.waves, 0.6f * kSeaInlandWaves);
  EXPECT_EQ(lake.ripples, sea.ripples);
  const float3 at = sea.top + float3(300.0f, 49.0f - 300.0f * 300.0f / 40000.0f, 0.0f);
  EXPECT_FALSE(seaUnder(sea, at));
  EXPECT_TRUE(seaUnder(lake, at));
  EXPECT_NEAR(seaHeight(lake, at), -1.0f, 0.02f);

  const float3 over = sea.top + float3(300.0f, 49.0f, 0.0f);
  const float3 up   = seaUp(sea, over);
  const float3 side = glm::normalize(glm::cross(up, float3(0.0f, 0.0f, 1.0f)));
  const float3 down = glm::normalize(-up + 0.4f * side), rising = glm::normalize(up + 0.4f * side);
  for(const float3 face : {up, -up}) {
    const InlandHit in = worldInlandHit(sea, over, down, face, false);
    EXPECT_TRUE(in.fromAbove);
    EXPECT_FALSE(in.passed);
    EXPECT_NEAR(glm::dot(in.normal, up), 1.0f, 1e-5f);
    const InlandHit out = worldInlandHit(sea, over, rising, face, true);
    EXPECT_FALSE(out.passed);
    EXPECT_NEAR(glm::dot(out.normal, up), -1.0f, 1e-5f);
  }
  EXPECT_TRUE(worldInlandHit(sea, over, down, up, true).passed);
  EXPECT_TRUE(worldInlandHit(sea, over, rising, up, false).passed);
  // a wall of the mesh's skirt: nothing to a path in the water; the surface, level, down a crack from the air
  EXPECT_TRUE(worldInlandHit(sea, over, down, side, true).passed);
  const InlandHit crack = worldInlandHit(sea, over, down, side, false);
  EXPECT_FALSE(crack.passed);
  EXPECT_NEAR(glm::dot(crack.normal, up), 1.0f, 1e-5f);
  // the end of a river's mesh under the sea, at its mouth: the sea's own surface is over it
  const float3 under = sea.top + float3(300.0f, -300.0f * 300.0f / 40000.0f - 0.2f, 0.0f);
  ASSERT_TRUE(seaUnder(sea, under));
  EXPECT_TRUE(worldInlandHit(sea, under, down, up, false).passed);
}

// In a wind the waves travel downwind: the same water a moment later, moved; in a calm it stands
TEST(WorldSea, ItsWavesTravelDownwind) {
  seaWaterMotion(0.0f, 0.0f);  // toward +x
  const SeaSlope now = seaSwellAt(float2(1.0f, 2.0f), 0.0f, 1.0f, 1.0f);
  seaWaterMotion(0.5f, 0.0f);
  const SeaSlope later = seaSwellAt(float2(1.0f, 2.0f), 0.0f, 1.0f, 1.0f);
  EXPECT_NE(now.slope.x, later.slope.x);
  seaWaterMotion(0.0f, 0.0f);
  EXPECT_EQ(seaSwellAt(float2(1.0f, 2.0f), 0.0f, 1.0f, 1.0f).slope.x, now.slope.x);
  seaWaterMotion(0.0f, kSeaCalmHeading);
}

// The water's reflection's lobe, which a light sample off it weighs (seaReflectionDensity), is the density
// its reflected rays go with: drawn as the path draws them (a slope from the footprint's Gaussian, the
// mirror about it by Fresnel's share), they land as often as it says; and it is the old renderer's
// Beckmann lobe with alpha^2 = 2 variance, times Fresnel, over 4 v.h
TEST(WorldSea, ItsReflectionsLobeIsWhereItsRaysGo) {
  const float3 n        = float3(0.0f, 1.0f, 0.0f);
  const float  variance = 0.01f;
  const float3 toEye    = glm::normalize(float3(std::sin(1.0f), std::cos(1.0f), 0.0f));  // 57 degrees off the normal
  // the old renderer's: Beckmann's distribution of alpha^2 = 2 variance, Fresnel's share, the mirror's 1 / (4 v.h)
  const auto beckmann = [&](float3 toLight) {
    const float3 h      = glm::normalize(toEye + toLight);
    const float  c      = glm::dot(h, n);
    const float  alpha2 = 2.0f * variance;
    const float  d      = std::exp(-(1.0f - c * c) / (c * c) / alpha2) / (kSeaPi * alpha2 * c * c * c * c);
    const float  vh     = glm::dot(toEye, h);
    return waterFresnel(vh, 1.0f, kWaterIor) * d * c / (4.0f * vh);
  };
  const float3 mirror = float3(-toEye.x, toEye.y, toEye.z);
  const float3 aside  = glm::normalize(mirror + float3(0.05f, 0.02f, 0.12f));
  for(const float3 l : {mirror, aside})
    EXPECT_NEAR(seaReflectionDensity(n, variance, toEye, l, 1.0f, kWaterIor), beckmann(l), 1e-4f * beckmann(l));
  EXPECT_EQ(seaReflectionDensity(n, 0.0f, toEye, mirror, 1.0f, kWaterIor), 0.0f) << "a mirror's only its ray finds";
  EXPECT_EQ(seaReflectionDensity(n, variance, toEye, -mirror, 1.0f, kWaterIor), 0.0f) << "under the surface";

  // the path's draws (world_path.h's worldWaterCross), counted into a cone about each direction
  uint32_t   state = 7u;
  const auto next  = [&state] {
    state = state * 747796405u + 2891336453u;
    return (float(state >> 8) + 0.5f) / 16777216.0f;
  };
  constexpr int   kDraws = 4000000;
  constexpr float kCone  = 0.02f;  // radians, half across
  int             in[2]  = {0, 0};
  const float3    along = float3(1.0f, 0.0f, 0.0f), across = float3(0.0f, 0.0f, 1.0f);
  for(int i = 0; i < kDraws; ++i) {
    const float  r      = std::sqrt(-2.0f * std::log(next()) * variance);
    const float  phi    = 2.0f * kSeaPi * next();
    const float3 facing = glm::normalize(n - along * (r * std::cos(phi)) - across * (r * std::sin(phi)));
    const float  vh     = glm::dot(toEye, facing);
    if(vh <= 0.0f || next() >= waterFresnel(vh, 1.0f, kWaterIor))
      continue;  // refracted
    const float3 l = 2.0f * vh * facing - toEye;
    in[0] += glm::dot(l, mirror) > std::cos(kCone) ? 1 : 0;
    in[1] += glm::dot(l, aside) > std::cos(kCone) ? 1 : 0;
  }
  const float cone = 2.0f * kSeaPi * (1.0f - std::cos(kCone));  // steradians
  EXPECT_NEAR(float(in[0]) / (float(kDraws) * cone), seaReflectionDensity(n, variance, toEye, mirror, 1.0f, kWaterIor),
              0.06f * seaReflectionDensity(n, variance, toEye, mirror, 1.0f, kWaterIor));
  EXPECT_NEAR(float(in[1]) / (float(kDraws) * cone), seaReflectionDensity(n, variance, toEye, aside, 1.0f, kWaterIor),
              0.1f * seaReflectionDensity(n, variance, toEye, aside, 1.0f, kWaterIor));
}

TEST(WorldSea, ItsWaterIsTheGroundsWaterItsOpticsAndItsWaves) {
  // one copy of the water's optics (water_optics.h) and waves (ground_water.h): the sea's Fresnel from the
  // air is the ground's water's, its molecules scatter as the ground's water's do, and its swell and ripples
  // are the ground's water's moved by the planet's clock
  for(const float c : {0.0f, 0.05f, 0.3f, 0.7f, 1.0f})
    EXPECT_FLOAT_EQ(waterFresnel(c, 1.0f, kWaterIor), groundWaterFresnel(c)) << c;
  EXPECT_FLOAT_EQ(seaScattered(0.4f).x - kSeaParticles * seaParticlePhase(0.4f), kWaterScattering.x * waterMoleculePhase(0.4f));
  EXPECT_EQ(kSeaExtinction.y, kWaterExtinction.y + kSeaParticles * (1.0f - kSeaParticleForward));
  seaWaterMotion(2.0f, 0.3f);
  const GroundWaves ground = groundWavesAt(groundMotion(2.0f * kSeaSwellTime, 0.3f), float2(3.0f, 4.0f), 0.01f, 0.8f);
  const SeaSlope    swell  = seaSwellAt(float2(3.0f, 4.0f), 0.01f, 0.8f, kSeaSwellTime);
  EXPECT_FLOAT_EQ(swell.slope.x, ground.slope.slope.x);
  EXPECT_FLOAT_EQ(swell.slope.y, ground.slope.slope.y);
  EXPECT_FLOAT_EQ(swell.variance, ground.slope.variance);
  const GroundSlope rippled = groundRipplesAt(groundMotion(2.0f, 0.3f), float2(1.0f, -2.0f), 0.02f, 0.6f);
  EXPECT_FLOAT_EQ(seaRipplesAt(float2(1.0f, -2.0f), 0.02f, 0.6f).slope.x, rippled.slope.x);
  seaWaterMotion(0.0f, kSeaCalmHeading);
}
