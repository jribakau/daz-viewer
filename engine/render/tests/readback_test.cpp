#include "engine/render/develop_pass.hpp"
#include "engine/render/readback.hpp"
#include "engine/scene/camera.hpp"

#include <glm/gtc/packing.hpp>
#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

using fv::render::Capture;
using fv::render::CaptureKind;
using fv::render::developedRgb8;
using fv::render::frameCrop;
using fv::render::linearRgb;
using fv::render::linearRows;
using fv::render::PixelRect;
using fv::render::TexelFormat;
using fv::render::Texels;
using fv::scene::Framing;
using fv::scene::Look;

namespace {
// Whether develop.slang's frameGuide leaves `pixel` of a `width` x `height` picture as it is, its
// frame at `rect`: the shader's test, in the shader's floats
bool guideLeaves(glm::vec4 rect, uint32_t width, uint32_t height, uint32_t x, uint32_t y) {
  if(rect.z >= 1.0f && rect.w >= 1.0f)
    return true;
  const glm::vec2 size{float(width), float(height)};
  const glm::vec2 lo = glm::vec2(rect.x, rect.y) * size, hi = (glm::vec2(rect.x, rect.y) + glm::vec2(rect.z, rect.w)) * size;
  const glm::vec2 p = glm::vec2(float(x), float(y)) + 0.5f;
  return !(p.x < lo.x || p.y < lo.y || p.x > hi.x || p.y > hi.y);
}

bool inside(const PixelRect& crop, uint32_t x, uint32_t y) {
  return x >= crop.x && x < crop.x + crop.width && y >= crop.y && y < crop.y + crop.height;
}

// Texels of `format` holding `texels` (RGBA)
Texels texelsOf(TexelFormat format, const std::vector<glm::vec4>& texels) {
  Texels out{.format = format};
  for(const glm::vec4& texel : texels) {
    if(format == TexelFormat::Rgba16f) {
      const uint64_t halves = glm::packHalf4x16(texel);
      const auto*    bytes  = reinterpret_cast<const std::byte*>(&halves);
      out.bytes.insert(out.bytes.end(), bytes, bytes + sizeof(halves));
    } else {
      const auto* bytes = reinterpret_cast<const std::byte*>(&texel);
      out.bytes.insert(out.bytes.end(), bytes, bytes + sizeof(texel));
    }
  }
  return out;
}

// What the develop pass makes of `light` before its tone map, with the look's exposure as it is set
glm::vec3 exposed(const Look& look, glm::vec3 light) {
  const auto rows = linearRows(look);
  return {glm::dot(rows[0], light), glm::dot(rows[1], light), glm::dot(rows[2], light)};
}
}  // namespace

TEST(Readback, WithoutAFrameTheWholePictureIsKept) {
  EXPECT_EQ(frameCrop(Framing{}.rect(16.0f / 9.0f), 1920, 1080), (PixelRect{0, 0, 1920, 1080}));
}

TEST(Readback, TheCropIsEveryPixelTheFrameGuideLeavesAndNoOther) {
  // views of either shape and odd sizes, under each frame the app offers and one of the view's own
  const float frames[] = {16.0f / 9.0f, 3.0f / 2.0f, 4.0f / 3.0f, 1.0f, 4.0f / 5.0f, 2.0f / 3.0f, 9.0f / 16.0f, 2.39f};
  const std::pair<uint32_t, uint32_t> views[] = {{1600, 900}, {1013, 767}, {640, 1137}, {333, 333}, {1, 1}};
  for(const auto [width, height] : views)
    for(const float aspect : frames) {
      const glm::vec4 rect = Framing{.aspect = aspect}.rect(float(width) / float(height));
      const PixelRect crop = frameCrop(rect, width, height);
      for(uint32_t y = 0; y < height; ++y)
        for(uint32_t x = 0; x < width; ++x)
          ASSERT_EQ(inside(crop, x, y), guideLeaves(rect, width, height, x, y))
              << width << " x " << height << ", frame " << aspect << ", pixel " << x << ", " << y;
    }
}

TEST(Readback, TheCropHasTheFramesShape) {
  for(const float aspect : {1.0f, 4.0f / 5.0f, 2.39f}) {
    const PixelRect crop = frameCrop(Framing{.aspect = aspect}.rect(16.0f / 9.0f), 1920, 1080);
    EXPECT_NEAR(float(crop.width) / float(crop.height), aspect, 0.01f) << aspect;
    // centred, a pixel either way for the rounding
    EXPECT_NEAR(float(crop.x) + 0.5f * float(crop.width), 960.0f, 1.0f);
    EXPECT_NEAR(float(crop.y) + 0.5f * float(crop.height), 540.0f, 1.0f);
  }
}

TEST(Readback, TheDevelopedPictureIsItsLevelsRoundedAsTheSwapchainsCopyRoundsThem) {
  Capture     capture{.kind = CaptureKind::Developed, .width = 3, .height = 2};
  const float nan = std::numeric_limits<float>::quiet_NaN();
  // a level and a half, the brightest and darkest past their ends (the dither's), a NaN, the alpha dropped
  capture.picture = texelsOf(TexelFormat::Rgba16f, {{0.0f, 1.0f, 0.5f, 0.0f},
                                                    {1.6f / 255.0f, 1.4f / 255.0f, 254.6f / 255.0f, 1.0f},
                                                    {-0.01f, 1.01f, nan, 1.0f},
                                                    {0.25f, 0.75f, 0.1f, 1.0f},
                                                    {1.0f, 1.0f, 1.0f, 1.0f},
                                                    {0.0f, 0.0f, 0.0f, 1.0f}});
  const std::vector<uint8_t> rgb = developedRgb8(capture);
  ASSERT_EQ(rgb.size(), 3u * 2u * 3u);
  const std::vector<uint8_t> expected = {0, 255, 128, 2, 1, 255, 0, 255, 0, 64, 191, 25, 255, 255, 255, 0, 0, 0};
  for(size_t i = 0; i < expected.size(); ++i)
    EXPECT_NEAR(rgb[i], expected[i], 1) << i;  // a half float's rounding of the level, at most one
  EXPECT_EQ(rgb[3], 2);                        // 1.6 rounds up
  EXPECT_EQ(rgb[4], 1);                        // 1.4 down
  EXPECT_EQ(rgb[8], 0);                        // the NaN black
}

TEST(Readback, APictureOfTheWrongSizeOrKindMakesNoPixels) {
  Capture capture{.kind = CaptureKind::Developed, .width = 2, .height = 2};
  capture.picture = texelsOf(TexelFormat::Rgba16f, {{0.0f, 0.0f, 0.0f, 1.0f}});
  EXPECT_TRUE(developedRgb8(capture).empty());
  capture.kind = CaptureKind::Linear;
  EXPECT_TRUE(developedRgb8(capture).empty());
  EXPECT_TRUE(linearRgb(capture).empty());  // and a Linear capture with no light read
}

TEST(Readback, TheLinearLightIsExposedAndWhiteBalancedAsTheDevelopPassTakesIt) {
  const Look      look{.exposure = 2.0f, .whiteBalanceK = 4000.0f, .tint = 0.01f};
  const glm::vec3 a(0.2f, 0.5f, 1.5f), b(40.0f, 3.0f, 0.0f);
  Capture         capture{.kind = CaptureKind::Linear, .width = 2, .height = 1, .rows = linearRows(look)};
  capture.light                = texelsOf(TexelFormat::Rgba32f, {glm::vec4(a, 0.0f), glm::vec4(b, 1.0f)});
  const std::vector<float> rgb = linearRgb(capture);
  ASSERT_EQ(rgb.size(), 6u);
  const glm::vec3 ea = exposed(look, a), eb = exposed(look, b);
  for(int c = 0; c < 3; ++c) {
    EXPECT_FLOAT_EQ(rgb[c], ea[c]) << c;
    EXPECT_FLOAT_EQ(rgb[3 + c], eb[c]) << c;  // past 1, unclamped
  }
}

TEST(Readback, ANightsLightIsTheScenesWithItsScaleTakenOut) {
  // the light kept at 4^8 for the half floats, the exposure under it by as much (Renderer::developedLook):
  // the picture as it is, and the scene's light read back as it is, not 65536 times over
  constexpr float scale = 65536.0f;
  const Look      metered{.exposure = 1.2e5f, .whiteBalanceK = 5000.0f};
  Look            developed = metered;
  developed.exposure /= scale;
  const glm::vec3 scene(2e-6f, 3e-6f, 4e-6f);
  Capture capture{.kind = CaptureKind::Linear, .width = 1, .height = 1, .rows = linearRows(developed), .lightScale = scale};
  capture.light                = texelsOf(TexelFormat::Rgba32f, {glm::vec4(scene * scale, 1.0f)});
  const std::vector<float> rgb = linearRgb(capture);
  ASSERT_EQ(rgb.size(), 3u);
  const glm::vec3 shown = exposed(metered, scene);
  for(int c = 0; c < 3; ++c)
    EXPECT_NEAR(rgb[c], shown[c], 1e-4f * shown[c]) << c;
  const glm::vec3 read = fv::render::sceneLightOf(capture, glm::vec3(rgb[0], rgb[1], rgb[2]));
  for(int c = 0; c < 3; ++c)
    EXPECT_NEAR(read[c], scene[c], 1e-3f * scene[c]) << c;
  // an exposure of 0 can't be undone: nothing is read
  capture.rows = linearRows(Look{.exposure = 0.0f});
  EXPECT_EQ(fv::render::sceneLightOf(capture, glm::vec3(1.0f)), glm::vec3(0.0f));
}

TEST(Readback, TheLinearLightBlendsFromRayReconstructionsAsThePictureDoes) {
  Capture capture{.kind = CaptureKind::Linear, .width = 1, .height = 1, .lightShare = 0.25f};
  capture.light          = texelsOf(TexelFormat::Rgba32f, {{4.0f, 0.0f, 1.0f, 1.0f}});
  capture.denoised       = texelsOf(TexelFormat::Rgba16f, {{0.0f, 8.0f, 1.0f, 1.0f}});
  std::vector<float> rgb = linearRgb(capture);
  ASSERT_EQ(rgb.size(), 3u);
  EXPECT_FLOAT_EQ(rgb[0], 1.0f);
  EXPECT_FLOAT_EQ(rgb[1], 6.0f);
  EXPECT_FLOAT_EQ(rgb[2], 1.0f);

  // the network's alone: the still's light isn't read
  capture.lightShare = 0.0f;
  capture.light      = {};
  rgb                = linearRgb(capture);
  ASSERT_EQ(rgb.size(), 3u);
  EXPECT_FLOAT_EQ(rgb[1], 8.0f);
}

TEST(Readback, TheLinearLightStaysWithinAHalfFloatsRangeAndANanIsBlack) {
  const float infinity = std::numeric_limits<float>::infinity();
  // through a white balance, whose matrix mixes the channels: neither spreads to the others
  Capture capture{.kind = CaptureKind::Linear, .width = 2, .height = 1, .rows = linearRows(Look{.whiteBalanceK = 4000.0f})};
  capture.light = texelsOf(TexelFormat::Rgba32f,
                           {{1e6f, -1e6f, std::numeric_limits<float>::quiet_NaN(), 1.0f}, {0.5f, 0.5f, infinity, 1.0f}});
  const std::vector<float> rgb = linearRgb(capture);
  ASSERT_EQ(rgb.size(), 6u);
  for(const float channel : rgb) {
    EXPECT_TRUE(std::isfinite(channel));
    EXPECT_LE(std::abs(channel), 65504.0f);
  }
  // through no matrix, each channel as it was, the NaN black
  capture.rows                   = Capture{}.rows;
  const std::vector<float> plain = linearRgb(capture);
  ASSERT_EQ(plain.size(), 6u);
  EXPECT_FLOAT_EQ(plain[0], 65504.0f);
  EXPECT_FLOAT_EQ(plain[1], -65504.0f);
  EXPECT_EQ(plain[2], 0.0f);
  EXPECT_NEAR(plain[3], 0.5f, 1e-5f);
  EXPECT_FLOAT_EQ(plain[5], 65504.0f);
}

TEST(Readback, ALinearCapturesExposureIsTheLooksAsSetWhicheverToneMap) {
  // ACES's curve takes the exposure scaled (Look::kAcesExposureScale); the EXR doesn't
  const glm::vec3 grey(0.18f);
  const glm::vec3 neutral = exposed(Look{.exposure = 1.5f}, grey);
  const glm::vec3 aces    = exposed(Look{.toneMap = Look::ToneMap::Aces, .exposure = 1.5f}, grey);
  for(int c = 0; c < 3; ++c) {
    EXPECT_NEAR(neutral[c], 1.5f * 0.18f, 1e-5f) << c;  // 6500 K: the exposure alone
    EXPECT_FLOAT_EQ(aces[c], neutral[c]) << c;
  }
  // the white balance as the develop pass has it
  const Look warm{.whiteBalanceK = 3000.0f};
  const auto rows = linearRows(warm), developed = fv::render::developInputRows(warm);
  for(int r = 0; r < 3; ++r)
    for(int c = 0; c < 3; ++c)
      EXPECT_FLOAT_EQ(rows[r][c], developed[r][c]) << r << ", " << c;
}
