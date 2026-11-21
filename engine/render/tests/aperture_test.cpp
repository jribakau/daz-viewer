#include "engine/render/shaders/aperture.h"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

using namespace fv::render::shaderio;

namespace {
// The aperture's points for a grid of `n` x `n` uniform numbers, each at its cell's centre
std::vector<float2> points(int blades, float rotation, int n = 200) {
  std::vector<float2> out;
  for(int i = 0; i < n; ++i)
    for(int j = 0; j < n; ++j)
      out.push_back(sampleAperture((float(i) + 0.5f) / float(n), (float(j) + 0.5f) / float(n), blades, rotation));
  return out;
}

float cross(float2 a, float2 b) {
  return a.x * b.y - a.y * b.x;
}
}  // namespace

TEST(Aperture, ARoundOneCoversTheUnitDiscEvenly) {
  const auto all   = points(0, 0.0f);
  size_t     inner = 0;
  float2     mean(0.0f);
  for(const float2 p : all) {
    EXPECT_LE(glm::length(p), 1.0f + 1e-6f);
    inner += glm::length(p) < 0.5f ? 1 : 0;
    mean += p / float(all.size());
  }
  EXPECT_NEAR(double(inner) / double(all.size()), 0.25, 0.01);  // a quarter of the area within half the radius
  EXPECT_NEAR(glm::length(mean), 0.0f, 1e-3f);
}

TEST(Aperture, ABladedOneStaysInItsPolygonAndCoversItEvenly) {
  const int           blades   = 6;
  const float         rotation = 0.3f;
  const auto          all      = points(blades, rotation);
  std::vector<size_t> perWedge(blades, 0);
  float2              mean(0.0f);
  for(const float2 p : all) {
    for(int k = 0; k < blades; ++k) {
      const float  a0 = rotation + float(k) * kApertureTurn / float(blades), a1 = a0 + kApertureTurn / float(blades);
      const float2 c0(std::cos(a0), std::sin(a0)), c1(std::cos(a1), std::sin(a1));
      EXPECT_GE(cross(c1 - c0, p - c0), -1e-5f);  // on the inner side of each edge
    }
    float angle = std::atan2(p.y, p.x) - rotation;
    angle -= kApertureTurn * std::floor(angle / kApertureTurn);
    ++perWedge[size_t(std::min(int(angle / (kApertureTurn / float(blades))), blades - 1))];
    mean += p / float(all.size());
  }
  for(const size_t count : perWedge)
    EXPECT_NEAR(double(count) / double(all.size()), 1.0 / blades, 0.01);
  EXPECT_NEAR(glm::length(mean), 0.0f, 1e-3f);
  // its corners are on the unit circle, the first at the rotation
  const float2 corner = sampleAperture(0.0f, 1.0f, blades, rotation);
  EXPECT_NEAR(corner.x, std::cos(rotation), 1e-6f);
  EXPECT_NEAR(corner.y, std::sin(rotation), 1e-6f);
}
