#include "engine/render/studio.hpp"

#include <gtest/gtest.h>

using namespace fv::render;

namespace {
void expectNear(const glm::vec3& actual, const glm::vec3& expected, float tolerance) {
  EXPECT_NEAR(actual.x, expected.x, tolerance);
  EXPECT_NEAR(actual.y, expected.y, tolerance);
  EXPECT_NEAR(actual.z, expected.z, tolerance);
}
}  // namespace

TEST(Studio, TheBlurAmountIsTheAppsHdrBlur) {
  // the port test's 0.35 on the 512 x 256 studio: log2(0.35 * 512 / 2 pi) - 1 levels of 9
  EXPECT_NEAR(environmentBlur(0.35f, 512, 256), 0.42599230f, 1e-6f);
  EXPECT_EQ(environmentBlur(0.0f, 512, 256), 0.0f);
  EXPECT_EQ(environmentBlur(1e-4f, 512, 256), 0.0f);  // sharper than the image: none
  EXPECT_EQ(environmentBlur(1e6f, 512, 256), 1.0f);
  EXPECT_EQ(environmentBlur(0.35f, 1, 1), 0.0f);  // a single pixel has nothing to blur with
}

TEST(Studio, TheStudioIsTheAppsPixelForPixel) {
  // values from fv_lighting.cpp's studioImage, transcribed apart from this port
  const std::vector<glm::vec4> studio = studioImage();
  ASSERT_EQ(studio.size(), 512u * 256u);
  auto at = [&](uint32_t i, uint32_t j) { return glm::vec3(studio[size_t(j) * 512 + i]); };
  expectNear(at(0, 0), {6.39811316f, 6.41311302f, 6.44311273f}, 1e-5f);         // under the softbox
  expectNear(at(100, 128), {0.188609817f, 0.196904166f, 0.213615581f}, 1e-6f);  // a wall at the horizon
  expectNear(at(300, 250), {0.05f, 0.05f, 0.055f}, 1e-6f);                      // the floor
  expectNear(at(71, 98), {9.35719516f, 8.73084272f, 7.7511052f}, 1e-5f);        // the warm panel
  expectNear(at(318, 107), {4.07511428f, 4.59667616f, 5.38398633f}, 1e-5f);     // the cool one
  EXPECT_EQ(studio[0].w, 1.0f);
}
