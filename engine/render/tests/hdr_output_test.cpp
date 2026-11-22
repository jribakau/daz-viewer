#include "engine/render/display_hdr.hpp"
#include "engine/render/render_settings.hpp"
#include "engine/render/shaders/hdr_output.h"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

using namespace fv::render;
namespace io = fv::render::shaderio;

TEST(HdrOutput, LevelsAreTheDisplaysUnlessTheSettingsSay) {
  // what Windows and the EDID say
  const DisplayHdr display{.hdr = true, .sdrWhiteNits = 240.0f, .peakNits = 600.0f};
  HdrLevels        levels = hdrLevels(display, 0, 0);
  EXPECT_FLOAT_EQ(levels.whiteNits, 240.0f);
  EXPECT_FLOAT_EQ(levels.peakNits, 600.0f);
  EXPECT_FLOAT_EQ(levels.peak(), 2.5f);
  // the Render tab's own levels
  levels = hdrLevels(display, 100, 1000);
  EXPECT_FLOAT_EQ(levels.whiteNits, 100.0f);
  EXPECT_FLOAT_EQ(levels.peak(), 10.0f);
  // unknown: Windows' default white and an HDR10 display's usual peak
  levels = hdrLevels({.hdr = true}, 0, 0);
  EXPECT_FLOAT_EQ(levels.whiteNits, kUnknownSdrWhiteNits);
  EXPECT_FLOAT_EQ(levels.peakNits, kUnknownPeakNits);
  // a peak under white is white: no headroom, the SDR picture as it is
  levels = hdrLevels(display, 400, 0);
  EXPECT_FLOAT_EQ(levels.peakNits, 600.0f);
  levels = hdrLevels({.hdr = true, .sdrWhiteNits = 480.0f, .peakNits = 400.0f}, 0, 0);
  EXPECT_FLOAT_EQ(levels.peak(), 1.0f);
}

TEST(HdrOutput, WindowsSdrWhiteLevelCountsInThousandthsOfScRgbsWhite) {
  EXPECT_FLOAT_EQ(sdrWhiteNits(1000), 80.0f);
  EXPECT_FLOAT_EQ(sdrWhiteNits(2500), 200.0f);
}

TEST(HdrOutput, AcesShoulderIsOpenedFromItsKneeToThePeak) {
  const float knee = io::kHdrAcesKnee, peak = 4.0f;
  // the SDR value up to the knee
  EXPECT_FLOAT_EQ(io::hdrOpenShoulder(0.3f, knee, peak), 0.3f);
  EXPECT_FLOAT_EQ(io::hdrOpenShoulder(knee, knee, peak), knee);
  // the peak where SDR reaches white
  EXPECT_FLOAT_EQ(io::hdrOpenShoulder(1.0f, knee, peak), peak);
  // the same slope at the knee: a step past it rises as the SDR value does
  const float step = 1e-3f;
  EXPECT_NEAR((io::hdrOpenShoulder(knee + step, knee, peak) - knee) / step, 1.0f, 2e-2f);
  // rising all the way
  float last = 0.0f;
  for(int i = 0; i <= 50; ++i) {
    const float v = io::hdrOpenShoulder(knee + (1.0f - knee) * float(i) / 50.0f, knee, peak);
    EXPECT_GE(v, last) << i;
    last = v;
  }
  // no headroom: the SDR value
  EXPECT_FLOAT_EQ(io::hdrOpenShoulder(0.9f, knee, 1.0f), 0.9f);
}

TEST(HdrOutput, NeutralCompressesToThePeakAndIsTheSdrCurveAtAPeakOfOne) {
  // under its knee, the identity less its reflection, as in SDR
  const glm::vec3 low = io::hdrNeutral(glm::vec3(0.5f, 0.3f, 0.2f), 4.0f);
  EXPECT_NEAR(low.x, 0.46f, 1e-5f);
  EXPECT_NEAR(low.z, 0.16f, 1e-5f);
  // a bright light comes under the peak, not SDR white
  const glm::vec3 bright = io::hdrNeutral(glm::vec3(50.0f), 4.0f);
  EXPECT_LT(bright.x, 4.0f);
  EXPECT_GT(bright.x, 1.0f);
  EXPECT_LE(io::hdrNeutral(glm::vec3(50.0f), 1.0f).x, 1.0f);
}

TEST(HdrOutput, TheGainIsOneWhereTheSdrCurveDoesntCompress) {
  const glm::vec3 dim(0.2f);
  EXPECT_FLOAT_EQ(io::hdrGain(false, dim, io::hdrNeutral(dim, 1.0f), 4.0f), 1.0f);
  EXPECT_FLOAT_EQ(io::hdrGain(true, dim, glm::vec3(0.3f), 4.0f), 1.0f);  // under ACES's knee
  // a highlight the SDR curve squeezed rises, and never past the peak over its SDR value
  const glm::vec3 bright(8.0f);
  const float     neutral = io::hdrGain(false, bright, io::hdrNeutral(bright, 1.0f), 4.0f);
  EXPECT_GT(neutral, 1.5f);
  EXPECT_LE(neutral * io::hdrNeutral(bright, 1.0f).x, 4.0f + 1e-4f);
  EXPECT_FLOAT_EQ(io::hdrGain(true, bright, glm::vec3(1.0f), 4.0f), 4.0f);
  // without headroom, none
  EXPECT_FLOAT_EQ(io::hdrGain(true, bright, glm::vec3(0.9f), 1.0f), 1.0f);
}

TEST(HdrOutput, PqEncodesNitsAsSt2084Does) {
  EXPECT_NEAR(io::pqEncode(0.0f), 0.0f, 1e-6f);
  EXPECT_NEAR(io::pqEncode(10000.0f), 1.0f, 1e-5f);
  // ST 2084's own points: 100 nits at 0.508, 1000 nits at 0.752
  EXPECT_NEAR(io::pqEncode(100.0f), 0.5081f, 1e-3f);
  EXPECT_NEAR(io::pqEncode(1000.0f), 0.7518f, 1e-3f);
  EXPECT_NEAR(io::pqEncode(20000.0f), 1.0f, 1e-5f);  // clamped
  // BT.709's white is BT.2020's white
  const glm::vec3 white = io::bt709ToBt2020(glm::vec3(1.0f));
  for(int c = 0; c < 3; ++c)
    EXPECT_NEAR(white[c], 1.0f, 1e-4f) << c;
  // a pure BT.709 red is inside BT.2020: every channel at or above 0
  const glm::vec3 red = io::bt709ToBt2020(glm::vec3(1.0f, 0.0f, 0.0f));
  EXPECT_GT(red.x, red.y);
  EXPECT_GE(red.z, 0.0f);
}

TEST(HdrOutput, TheSwapchainFormatIsTheSignalsWhereOfferedElseTheOthers) {
  using Signal                                  = RenderSettings::HdrSignal;
  const VkSurfaceFormatKHR              sdr     = {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
  const VkSurfaceFormatKHR              srgb8   = {VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
  const std::vector<VkSurfaceFormatKHR> both    = {srgb8, sdr, hdrFormatOf(Signal::ScRgb), hdrFormatOf(Signal::Hdr10)};
  const std::vector<VkSurfaceFormatKHR> pqOnly  = {sdr, hdrFormatOf(Signal::Hdr10)};
  const std::vector<VkSurfaceFormatKHR> sdrOnly = {srgb8, sdr};
  EXPECT_EQ(hdrFormatIn(both, Signal::Hdr10)->colorSpace, VK_COLOR_SPACE_HDR10_ST2084_EXT);
  EXPECT_EQ(hdrFormatIn(both, Signal::ScRgb)->format, VK_FORMAT_R16G16B16A16_SFLOAT);
  EXPECT_EQ(hdrFormatIn(pqOnly, Signal::ScRgb)->colorSpace, VK_COLOR_SPACE_HDR10_ST2084_EXT);
  EXPECT_FALSE(hdrFormatIn(sdrOnly, Signal::ScRgb));
  // SDR's UNORM, never an sRGB format: the picture is sRGB-encoded already
  EXPECT_EQ(sdrFormatIn(both).format, VK_FORMAT_B8G8R8A8_UNORM);
  // and back from the colour space
  EXPECT_EQ(hdrSignalOf(VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT), Signal::ScRgb);
  EXPECT_EQ(hdrSignalOf(VK_COLOR_SPACE_HDR10_ST2084_EXT), Signal::Hdr10);
  EXPECT_FALSE(hdrSignalOf(VK_COLOR_SPACE_SRGB_NONLINEAR_KHR));
}

TEST(HdrOutput, HdrIsOnByDefaultAndTheLevelsKeepTheirRanges) {
  // on, as the old app's hdrDisplay: a display in HDR shows its highlights from the first run
  const RenderSettings defaults;
  EXPECT_TRUE(defaults.hdrDisplay);
  EXPECT_EQ(defaults.hdrPaperWhite, 0u);
  RenderSettings s;
  s.hdrPaperWhite         = 20;
  s.hdrPeak               = 50000;
  s.hdrSignal             = RenderSettings::HdrSignal(9);
  const RenderSettings in = s.sanitized();
  EXPECT_EQ(in.hdrPaperWhite, RenderSettings::kMinPaperWhite);
  EXPECT_EQ(in.hdrPeak, RenderSettings::kMaxHdrPeak);
  EXPECT_EQ(in.hdrSignal, RenderSettings::HdrSignal::ScRgb);
  // 0 stays: Windows' white, the display's peak
  s.hdrPaperWhite = 0;
  s.hdrPeak       = 0;
  EXPECT_EQ(s.sanitized().hdrPaperWhite, 0u);
  EXPECT_EQ(s.sanitized().hdrPeak, 0u);
  // HDR is the display's: no still starts over for it
  RenderSettings sdr = defaults;
  sdr.hdrDisplay     = false;
  EXPECT_FALSE(RenderSettings::restartsStill(defaults, sdr));
}
