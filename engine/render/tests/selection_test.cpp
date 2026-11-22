#include "engine/render/selection_pass.hpp"
#include "engine/render/shaders/camera_ray.h"
#include "engine/render/shaders/selection.h"
#include "engine/scene/camera.hpp"

#include <glm/glm.hpp>
#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <vector>

using fv::render::pickPixel;
using fv::render::shaderio::cameraRayDirection;
using fv::render::shaderio::kOutlineReach;
using fv::render::shaderio::kOutlineWidth;
using fv::render::shaderio::outlineBit;
using fv::render::shaderio::outlineCover;
using fv::render::shaderio::selectionStops;

namespace {

void expectNear(const glm::vec3& actual, const glm::vec3& expected, float within = 1e-5f) {
  EXPECT_NEAR(glm::distance(actual, expected), 0.0f, within)
      << "(" << actual.x << ", " << actual.y << ", " << actual.z << ") where (" << expected.x << ", " << expected.y
      << ", " << expected.z << ") was expected";
}

// The direction of the ray through the centre of `pixel` of a `width` x `height` view of `frame`
glm::vec3 throughPixel(const fv::scene::RayFrame& frame, glm::uvec2 pixel, uint32_t width, uint32_t height) {
  return cameraRayDirection(frame.forward, frame.right, frame.up, glm::vec2(pixel) + 0.5f, glm::vec2(float(width), float(height)));
}

// Where a point in the world lands in the view, in pixels from its top left corner: the ray frame's
// projection, the inverse of cameraRayDirection
glm::vec2 projected(const fv::scene::RayFrame& frame, const glm::vec3& point, uint32_t width, uint32_t height) {
  const glm::vec3 d     = point - frame.eye;
  const float     depth = glm::dot(d, frame.forward);
  const float     x     = glm::dot(d, frame.right) / glm::dot(frame.right, frame.right) / depth;
  const float     y     = -glm::dot(d, frame.up) / glm::dot(frame.up, frame.up) / depth;
  return (glm::vec2(x, y) * 0.5f + 0.5f) * glm::vec2(float(width), float(height));
}

// An outline window of the pixels at `offsets` from its centre
uint32_t windowOf(std::initializer_list<glm::ivec2> offsets) {
  uint32_t window = 0;
  for(const glm::ivec2 offset : offsets)
    window |= outlineBit(offset.x, offset.y);
  return window;
}

// Each pixel's cover over a mask of `width` x `height` (true where the selected prop shows), as the
// shader gathers its window
std::vector<float> coverOf(const std::vector<bool>& mask, int width, int height) {
  std::vector<float> cover(mask.size());
  for(int y = 0; y < height; ++y)
    for(int x = 0; x < width; ++x) {
      uint32_t window = 0;
      for(int dy = -kOutlineReach; dy <= kOutlineReach; ++dy)
        for(int dx = -kOutlineReach; dx <= kOutlineReach; ++dx) {
          const int px = x + dx, py = y + dy;
          if(px >= 0 && py >= 0 && px < width && py < height && mask[size_t(py * width + px)])
            window |= outlineBit(dx, dy);
        }
      cover[size_t(y * width + x)] = outlineCover(window);
    }
  return cover;
}

}  // namespace

TEST(Selection, APointOfTheViewIsThePixelItLiesIn) {
  EXPECT_EQ(pickPixel({0.0f, 0.0f}, 1920, 1080), glm::uvec2(0, 0));
  EXPECT_EQ(pickPixel({0.5f, 0.5f}, 1920, 1080), glm::uvec2(960, 540));
  EXPECT_EQ(pickPixel({0.25f, 0.75f}, 100, 40), glm::uvec2(25, 30));
  EXPECT_EQ(pickPixel({0.2549f, 0.7749f}, 100, 40), glm::uvec2(25, 30));   // anywhere in the pixel
  EXPECT_EQ(pickPixel({1.0f, 1.0f}, 1920, 1080), glm::uvec2(1919, 1079));  // the far edge is the last pixel's
}

TEST(Selection, APointOutsideTheViewIsItsNearestEdgesPixel) {
  EXPECT_EQ(pickPixel({-0.1f, 1.5f}, 64, 32), glm::uvec2(0, 31));
  const float nan = std::numeric_limits<float>::quiet_NaN();
  EXPECT_EQ(pickPixel({nan, nan}, 64, 32), glm::uvec2(0, 0));
  EXPECT_EQ(pickPixel({0.5f, 0.5f}, 0, 0), glm::uvec2(0, 0));  // a view of no size
}

TEST(Selection, TheRayThroughTheViewsCentreLooksAtTheTarget) {
  const fv::scene::CameraView view{.eye = {1.0f, 1.6f, 4.0f}, .target = {0.0f, 1.0f, 0.0f}};
  const auto                  frame = fv::scene::rayFrame(view, {}, 1920, 1080);
  const glm::vec3             centre =
      cameraRayDirection(frame.forward, frame.right, frame.up, glm::vec2(960.0f, 540.0f), glm::vec2(1920.0f, 1080.0f));
  expectNear(centre, glm::normalize(view.target - view.eye));
  // an odd view's middle pixel's centre is its centre
  const auto odd = fv::scene::rayFrame(view, {}, 101, 51);
  expectNear(throughPixel(odd, {50, 25}, 101, 51), glm::normalize(view.target - view.eye));
}

TEST(Selection, TheCornersRaysSpanTheFieldAndTheRowsRunDown) {
  const fv::scene::CameraView view{.eye = {0.0f, 1.0f, 5.0f}, .target = {0.0f, 1.0f, 0.0f}};
  const auto                  frame = fv::scene::rayFrame(view, {}, 800, 600);
  const glm::vec2             size(800.0f, 600.0f);
  expectNear(cameraRayDirection(frame.forward, frame.right, frame.up, {0.0f, 0.0f}, size),
             glm::normalize(frame.forward - frame.right + frame.up));  // the top left corner
  expectNear(cameraRayDirection(frame.forward, frame.right, frame.up, size, size),
             glm::normalize(frame.forward + frame.right - frame.up));  // the bottom right
  // a lower row looks lower, a column further right looks further right
  EXPECT_LT(throughPixel(frame, {400, 500}, 800, 600).y, throughPixel(frame, {400, 100}, 800, 600).y);
  EXPECT_GT(throughPixel(frame, {700, 300}, 800, 600).x, throughPixel(frame, {100, 300}, 800, 600).x);
}

TEST(Selection, APixelsRayMeetsWhatLandsAtItsCentre) {
  // through a frame guide and a long lens, as the path tracer's rays are made
  const fv::scene::CameraView view{.eye = {0.3f, 1.4f, 2.5f}, .target = {0.0f, 1.1f, 0.0f}, .lens = {.focalLengthMm = 85.0f}};
  const auto frame = fv::scene::rayFrame(view, {.aspect = 4.0f / 5.0f}, 1280, 720);
  for(const glm::uvec2 pixel : {glm::uvec2(0, 0), glm::uvec2(37, 12), glm::uvec2(640, 360), glm::uvec2(1279, 719)}) {
    const glm::vec3 point = frame.eye + throughPixel(frame, pixel, 1280, 720) * 3.0f;
    const glm::vec2 at    = projected(frame, point, 1280, 720);
    EXPECT_NEAR(at.x, float(pixel.x) + 0.5f, 1e-3f);
    EXPECT_NEAR(at.y, float(pixel.y) + 0.5f, 1e-3f);
    EXPECT_EQ(pickPixel(at / glm::vec2(1280.0f, 720.0f), 1280, 720), pixel);  // and a pick there picks it
  }
}

TEST(Selection, ASurfaceStopsTheRayFromHalfOpaque) {
  EXPECT_TRUE(selectionStops(1.0f));
  EXPECT_TRUE(selectionStops(0.5f));
  EXPECT_FALSE(selectionStops(0.49f));
  EXPECT_FALSE(selectionStops(0.0f));  // a cut-out's hole: the click goes through
}

TEST(Selection, TheOutlineLiesOutsideTheSelectionAndFadesOutPastItsWidth) {
  EXPECT_EQ(outlineCover(0), 0.0f);                                   // nothing selected near
  EXPECT_EQ(outlineCover(windowOf({{0, 0}, {1, 0}, {0, 1}})), 0.0f);  // a pixel of the selection itself
  EXPECT_EQ(outlineCover(windowOf({{1, 0}})), 1.0f);                  // beside it
  EXPECT_EQ(outlineCover(windowOf({{-1, -1}})), 1.0f);                // a corner away
  EXPECT_EQ(outlineCover(windowOf({{0, 2}})), 1.0f);                  // two pixels out: within its width
  const float knight = outlineCover(windowOf({{2, 1}}));              // sqrt 5 out: its fading edge
  EXPECT_GT(knight, 0.0f);
  EXPECT_LT(knight, 1.0f);
  EXPECT_NEAR(knight, kOutlineWidth + 0.5f - std::sqrt(5.0f), 1e-6f);
  EXPECT_LT(outlineCover(windowOf({{2, 2}})), knight);  // farther, fainter
  // the nearest of several counts
  EXPECT_EQ(outlineCover(windowOf({{2, 2}, {-1, 0}})), 1.0f);
}

TEST(Selection, TheWindowReachesAsFarAsTheOutline) {
  // a pixel past the window is kOutlineReach + 1 away or more, where the outline is gone
  EXPECT_LE(kOutlineWidth + 0.5f, float(kOutlineReach + 1));
  // every bit of the window its own, within a 32-bit word
  uint32_t all = 0;
  for(int dy = -kOutlineReach; dy <= kOutlineReach; ++dy)
    for(int dx = -kOutlineReach; dx <= kOutlineReach; ++dx) {
      EXPECT_EQ(all & outlineBit(dx, dy), 0u);
      all |= outlineBit(dx, dy);
    }
  EXPECT_EQ(all, (1u << ((2 * kOutlineReach + 1) * (2 * kOutlineReach + 1))) - 1u);
}

TEST(Selection, ASquaresOutlineRingsItAndLeavesItAndTheRestAlone) {
  constexpr int     kSide = 12;
  std::vector<bool> mask(kSide * kSide, false);
  for(int y = 4; y < 8; ++y)
    for(int x = 4; x < 8; ++x)
      mask[size_t(y * kSide + x)] = true;
  const std::vector<float> cover = coverOf(mask, kSide, kSide);
  const auto               at    = [&](int x, int y) { return cover[size_t(y * kSide + x)]; };
  for(int y = 4; y < 8; ++y)
    for(int x = 4; x < 8; ++x)
      EXPECT_EQ(at(x, y), 0.0f);  // the square itself, as the picture has it
  for(int x = 4; x < 8; ++x) {
    EXPECT_EQ(at(x, 3), 1.0f);  // a whole ring two pixels wide on every side
    EXPECT_EQ(at(x, 2), 1.0f);
    EXPECT_EQ(at(x, 8), 1.0f);
    EXPECT_EQ(at(x, 9), 1.0f);
    EXPECT_EQ(at(3, x), 1.0f);
    EXPECT_EQ(at(9, x), 1.0f);
    EXPECT_EQ(at(x, 0), 0.0f);  // four out: the picture as it was
    EXPECT_EQ(at(x, 11), 0.0f);
  }
  EXPECT_EQ(at(3, 3), 1.0f);  // its corners rounded: the diagonal's first pixel whole,
  EXPECT_LT(at(2, 2), 1.0f);  // the second fading
}

TEST(Selection, APickMeetsTheGroundWhereThePathTracerDrawsIt) {
  // looking down at 45 degrees from 2 m up, a square view: its centre's ray meets the floor 2 m ahead
  const fv::scene::CameraView view{.eye = {0, 2, 2}, .target = {0, 0, 0}};
  const fv::scene::RayFrame   frame  = fv::scene::rayFrame(view, {}, 101, 101);
  const glm::uvec2            centre = pickPixel({0.5f, 0.5f}, 101, 101);
  const auto                  met    = fv::render::groundMet(frame, centre, 101, 101, glm::vec4(0, 0, 0, 0));
  ASSERT_TRUE(met);
  expectNear(glm::vec3(*met), glm::vec3(0, 0, 0), 1e-4f);
  EXPECT_NEAR(met->w, 2.0f * std::sqrt(2.0f), 1e-4f);
  // past its fade disk's rim, or from below it, or looking up: none
  EXPECT_FALSE(fv::render::groundMet(frame, centre, 101, 101, glm::vec4(0, 5, 5, 1)));
  EXPECT_FALSE(fv::render::groundMet(frame, centre, 101, 101, glm::vec4(3, 0, 0, 0)));
  const fv::scene::RayFrame up = fv::scene::rayFrame({.eye = {0, 2, 2}, .target = {0, 4, 0}}, {}, 101, 101);
  EXPECT_FALSE(fv::render::groundMet(up, centre, 101, 101, glm::vec4(0, 0, 0, 0)));
}