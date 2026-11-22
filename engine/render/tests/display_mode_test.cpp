#include "engine/render/blas_layout.hpp"
#include "engine/render/display_mode.hpp"
#include "engine/render/shaders/display_modes.h"
#include "engine/render/shaders/shader_io.h"
#include "engine/render/still_pace.hpp"
#include "engine/scene/photometry.hpp"
#include "engine/scene/scene.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <set>
#include <string>

using namespace fv::render;
namespace io = fv::render::shaderio;

TEST(DisplayMode, EveryModeIsSavedByTheOldAppsNameAndReadBack) {
  // the old app's DisplayMode ids (options.ts), which its settings kept
  const char* const old[] = {"shaded", "clay",    "wireframe", "normals", "exposure", "material",
                             "object", "density", "facing",    "time",    "samples"};
  ASSERT_EQ(std::size(old), kDisplayModes.size());
  std::set<std::string> names;
  for(size_t i = 0; i < kDisplayModes.size(); ++i) {
    EXPECT_EQ(displayKey(kDisplayModes[i]), old[i]);
    EXPECT_EQ(displayModeOf(old[i]), kDisplayModes[i]);
    names.insert(std::string(displayName(kDisplayModes[i])));
  }
  EXPECT_EQ(names.size(), kDisplayModes.size());  // each its own name in the menu and the stats
  EXPECT_EQ(displayName(DisplayMode::Wire), "Wire");
  EXPECT_FALSE(displayModeOf("wire"));  // the menu's label isn't the settings' name
  EXPECT_FALSE(displayModeOf(""));
}

TEST(DisplayMode, ThePictureModesShowLightAndTheChecksDisplayValues) {
  for(const DisplayMode mode : {DisplayMode::Shaded, DisplayMode::Clay, DisplayMode::Wire, DisplayMode::Exposure, DisplayMode::Samples})
    EXPECT_TRUE(showsLight(mode)) << displayKey(mode);
  for(const DisplayMode mode : {DisplayMode::Normals, DisplayMode::Material, DisplayMode::Object, DisplayMode::Density,
                                DisplayMode::Facing, DisplayMode::Time})
    EXPECT_FALSE(showsLight(mode)) << displayKey(mode);
  // the old menu's two rows
  EXPECT_FALSE(checksScene(DisplayMode::Exposure));
  EXPECT_TRUE(checksScene(DisplayMode::Material));
  EXPECT_TRUE(checksScene(DisplayMode::Samples));
}

TEST(DisplayMode, OnlyAModeWhoseRaysDrawOtherwiseStartsTheStillOver) {
  // Exposure and Samples develop the picture's light otherwise: the still goes on
  EXPECT_TRUE(keepsStill(DisplayMode::Shaded, DisplayMode::Exposure));
  EXPECT_TRUE(keepsStill(DisplayMode::Exposure, DisplayMode::Samples));
  EXPECT_FALSE(keepsStill(DisplayMode::Shaded, DisplayMode::Clay));
  EXPECT_FALSE(keepsStill(DisplayMode::Clay, DisplayMode::Wire));
  EXPECT_FALSE(keepsStill(DisplayMode::Material, DisplayMode::Object));
  // each mode its own rays but those three
  std::set<uint32_t> views;
  for(const DisplayMode mode : kDisplayModes)
    views.insert(pathView(mode));
  EXPECT_EQ(views.size(), kDisplayModes.size() - 2);
  EXPECT_EQ(developView(DisplayMode::Exposure), io::kDevelopExposure);
  EXPECT_EQ(developView(DisplayMode::Samples), io::kDevelopSamples);
  EXPECT_EQ(developView(DisplayMode::Density), io::kDevelopFlat);
}

TEST(DisplayMode, TheModesWhoseRaysTakeTheExposureAreTracedAgainForANewOne) {
  // Wire's lines are traced at the exposure they're developed at, and a check's background with it
  EXPECT_TRUE(tracesExposure(DisplayMode::Wire));
  for(const DisplayMode mode :
      {DisplayMode::Normals, DisplayMode::Material, DisplayMode::Object, DisplayMode::Density, DisplayMode::Facing})
    EXPECT_TRUE(tracesExposure(mode)) << displayKey(mode);
  // the picture's light is developed through it, and Time's misses are timed, not the background
  for(const DisplayMode mode :
      {DisplayMode::Shaded, DisplayMode::Clay, DisplayMode::Exposure, DisplayMode::Samples, DisplayMode::Time})
    EXPECT_FALSE(tracesExposure(mode)) << displayKey(mode);
}

TEST(DisplayMode, TheNoteSaysWhyTimeOrSamplesIsntDrawnAsItSays) {
  // Time: made, being made, or failed (asked for again, being made again)
  EXPECT_EQ(displayNoteOf({.set = DisplayMode::Time}), DisplayNote::TimeStarting);
  EXPECT_EQ(displayNoteOf({.set = DisplayMode::Time, .timeFailed = true}), DisplayNote::TimeFailed);
  EXPECT_EQ(displayNoteOf({.set = DisplayMode::Time, .timeStarted = true}), DisplayNote::None);
  // Samples: the map, the moving view's picture, the denoiser starting, or none running
  EXPECT_EQ(displayNoteOf({.set = DisplayMode::Samples, .samplesMapped = true}), DisplayNote::None);
  EXPECT_EQ(displayNoteOf({.set = DisplayMode::Samples, .moving = true, .denoiserStarting = true}), DisplayNote::SamplesMoving);
  EXPECT_EQ(displayNoteOf({.set = DisplayMode::Samples, .denoiserStarting = true}), DisplayNote::SamplesStarting);
  EXPECT_EQ(displayNoteOf({.set = DisplayMode::Samples}), DisplayNote::SamplesOff);
  // the rest are drawn as they say, whatever else is so
  EXPECT_EQ(displayNoteOf({.set = DisplayMode::Clay, .timeFailed = true, .denoiserStarting = true}), DisplayNote::None);
}

TEST(DisplayMode, AStillOfDisplayValuesTakesFewerSamples) {
  EXPECT_EQ(stillSamplesIn(DisplayMode::Shaded, 500), 500u);
  EXPECT_EQ(stillSamplesIn(DisplayMode::Clay, 500), 500u);
  EXPECT_EQ(stillSamplesIn(DisplayMode::Normals, 500), kFlatStillSamples);
  EXPECT_EQ(stillSamplesIn(DisplayMode::Time, 32), 32u);  // never more than the settings'
}

TEST(DisplayColors, IdsOneApartAreFarApartInHueAndNoneIsBlack) {
  for(uint32_t id = 0; id < 200; ++id) {
    const glm::vec3 c = io::idColor(id), next = io::idColor(id + 1);
    EXPECT_GT(std::max(c.x, std::max(c.y, c.z)), 0.4f) << id;   // never dark
    EXPECT_GT(std::min(c.x, std::min(c.y, c.z)), 0.09f) << id;  // never pure
    EXPECT_GT(glm::length(c - next), 0.15f) << id;              // told apart from the next
  }
  // the same id, the same colour: a prop's node keeps its colour whatever else the scene holds
  EXPECT_EQ(io::objectId(7, 2), io::objectId(7, 2));
  EXPECT_EQ(io::objectId(7, 3), io::objectId(7, 2) + 1);
  EXPECT_NE(io::objectId(8, 0), io::objectId(7, 1));
}

TEST(DisplayColors, ExposuresMidGreyIsTheScenesOwn) {
  // one value for the bands, local exposure's curve and the scene's photometry (shaders/mid_grey.h)
  EXPECT_EQ(io::kMidGrey, float(fv::scene::kMidGrey));
  EXPECT_DOUBLE_EQ(fv::scene::kMidGrey, 0.18);
  EXPECT_EQ(io::exposureBand(io::kMidGrey), io::kFalseColorBands / 2);
}

TEST(DisplayColors, ViridisRunsFromItsVioletToItsYellow) {
  EXPECT_NEAR(io::viridis(0.0f).x, 0.267f, 1e-6f);
  EXPECT_NEAR(io::viridis(0.0f).z, 0.329f, 1e-6f);
  EXPECT_NEAR(io::viridis(1.0f).x, 0.992f, 1e-6f);
  EXPECT_NEAR(io::viridis(1.0f).y, 0.906f, 1e-6f);
  EXPECT_NEAR(io::viridis(2.0f).y, 0.906f, 1e-6f);  // clamped
  // brighter all the way
  float last = -1.0f;
  for(int i = 0; i <= 40; ++i) {
    const glm::vec3 c    = io::viridis(float(i) / 40.0f);
    const float     luma = 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
    EXPECT_GT(luma, last) << i;
    last = luma;
  }
}

TEST(DisplayColors, DensitysScaleRunsFromHalfAMillimetreToHalfAMetre) {
  EXPECT_FLOAT_EQ(io::triangleSizeRamp(std::exp2(-11.0f)), 0.0f);
  EXPECT_FLOAT_EQ(io::triangleSizeRamp(0.5f), 1.0f);
  EXPECT_FLOAT_EQ(io::triangleSizeRamp(0.0f), 0.0f);
  EXPECT_FLOAT_EQ(io::triangleSizeRamp(10.0f), 1.0f);
  // a subdivision level halves a triangle's side: a tenth of the ramp
  EXPECT_NEAR(io::triangleSizeRamp(0.01f) - io::triangleSizeRamp(0.005f), 0.1f, 1e-5f);
}

TEST(DisplayColors, TimesScaleHasTheAverageInTheMiddle) {
  EXPECT_FLOAT_EQ(io::pixelTimeRamp(1.0f), 0.5f);
  EXPECT_FLOAT_EQ(io::pixelTimeRamp(1.0f / 8.0f), 0.0f);
  EXPECT_FLOAT_EQ(io::pixelTimeRamp(8.0f), 1.0f);
  EXPECT_FLOAT_EQ(io::pixelTimeRamp(0.0f), 0.0f);
  // a pixel's slot is what its camera ray met first, a prop past the room in the rest's
  EXPECT_EQ(io::pixelTimeSlot(false, false, 5, 1024), io::kPixelTimeSky);
  EXPECT_EQ(io::pixelTimeSlot(true, true, 5, 1024), io::kPixelTimeGround);
  EXPECT_EQ(io::pixelTimeSlot(true, false, 5, 1024), io::kPixelTimeProp + 5);
  EXPECT_EQ(io::pixelTimeSlot(true, false, 2000, 1024), io::kPixelTimeOther);
}

TEST(DisplayColors, ExposuresBandsAreAStopWideAboutMidGrey) {
  EXPECT_EQ(io::exposureBand(0.18f), 4);
  EXPECT_EQ(io::exposureBand(0.18f * std::exp2(0.49f)), 4);
  EXPECT_EQ(io::exposureBand(0.18f * std::exp2(0.51f)), 5);
  EXPECT_EQ(io::exposureBand(0.36f), 5);
  EXPECT_EQ(io::exposureBand(0.09f), 3);
  EXPECT_EQ(io::exposureBand(100.0f), 8);
  EXPECT_EQ(io::exposureBand(0.0f), 0);
  // what the picture clips or crushes, whatever the stop
  EXPECT_EQ(io::exposureFalseColor(0.18f, glm::vec3(1.0f, 0.5f, 0.5f)), io::kClippedColor);
  EXPECT_EQ(io::exposureFalseColor(0.18f, glm::vec3(0.0f)), io::kCrushedColor);
  EXPECT_EQ(io::exposureFalseColor(0.18f, glm::vec3(0.5f)), io::exposureBandColor(4));
  // nvshaders' middle grey band, (188, 55, 84)
  EXPECT_NEAR(io::exposureBandColor(4).x * 255.0f, 188.0f, 1e-3f);
}

TEST(DisplayColors, WiresLinesCoverTheEdgesAndNotTheMiddle) {
  // a triangle whose barycentrics move by a hundredth across a pixel
  const glm::vec3 deltas(0.01f);
  EXPECT_FLOAT_EQ(io::wireCover(glm::vec3(1.0f / 3.0f), deltas), 0.0f);       // its middle
  EXPECT_FLOAT_EQ(io::wireCover(glm::vec3(0.5f, 0.5f, 0.0f), deltas), 1.0f);  // on an edge
  // within the line's half thickness, whole; past its soft edge, none
  EXPECT_FLOAT_EQ(io::wireCover(glm::vec3(0.5f, 0.4985f, 0.0015f), deltas), 1.0f);
  EXPECT_FLOAT_EQ(io::wireCover(glm::vec3(0.5f, 0.49f, 0.01f), deltas), 0.0f);
  // a pixel's footprint over a triangle's height over that corner: a unit right triangle's sides
  const glm::vec3 d = io::wireDeltas(glm::vec3(std::sqrt(2.0f), 1.0f, 1.0f), 1.0f, 0.01f);
  EXPECT_NEAR(d.y, 0.01f, 1e-6f);
  EXPECT_NEAR(d.x, 0.01f * std::sqrt(2.0f), 1e-6f);
}

TEST(DisplayColors, FacingIsMagentaWhereTheShadingNormalTurnsAway) {
  EXPECT_EQ(io::facingColor(-0.1f, 0.5f), io::kFacingAwayColor);
  EXPECT_EQ(io::facingColor(0.0f, 0.5f), io::kFacingAwayColor);
  EXPECT_FLOAT_EQ(io::facingColor(0.5f, 1.0f).x, 0.85f);  // square on: brightest
  EXPECT_FLOAT_EQ(io::facingColor(0.5f, 0.0f).y, 0.25f);  // edge on
}

TEST(DisplayColors, SamplesMapsTheSamplesAPixelNeedsToSettle) {
  // noise falls as one over the root of the samples: four times the noise squared needs four times them
  EXPECT_FLOAT_EQ(io::samplesNeeded(0.0004f, 100.0f, 0.01f, 16.0f, 500.0f), 400.0f);
  EXPECT_FLOAT_EQ(io::samplesNeeded(0.0001f, 100.0f, 0.01f, 16.0f, 500.0f), 100.0f);
  EXPECT_FLOAT_EQ(io::samplesNeeded(0.0f, 100.0f, 0.01f, 16.0f, 500.0f), 16.0f);     // settled at once: the fewest
  EXPECT_FLOAT_EQ(io::samplesNeeded(1.0f, 100.0f, 0.01f, 16.0f, 500.0f), 500.0f);    // past the cap: the cap
  EXPECT_FLOAT_EQ(io::samplesNeeded(-1.0f, 100.0f, 0.01f, 16.0f, 500.0f), 500.0f);   // too few to tell
  EXPECT_FLOAT_EQ(io::samplesNeeded(0.0001f, 100.0f, 0.0f, 16.0f, 500.0f), 500.0f);  // no threshold
  EXPECT_FLOAT_EQ(io::samplesRamp(16.0f, 16.0f, 512.0f), 0.0f);
  EXPECT_FLOAT_EQ(io::samplesRamp(512.0f, 16.0f, 512.0f), 1.0f);
  EXPECT_NEAR(io::samplesRamp(128.0f, 16.0f, 512.0f), 0.6f, 1e-6f);  // log2: 3 of 5 doublings
}

TEST(StillPace, AStillWaitingForItsDenoiserStopsShortAndItsHandOffEndsWithIt) {
  // 500 samples, the denoiser starting: 32 kept back, at whose doublings it is first denoised
  EXPECT_EQ(stillEndFor(500, true, 32), 468u);
  EXPECT_EQ(stillEndFor(500, false, 32), 500u);
  // a still of fewer than twice those keeps half its own back
  EXPECT_EQ(stillEndFor(32, true, 32), 16u);
  // the hand-off from the moving view's last frame ends where the still stops for now, so its frames do
  EXPECT_EQ(handoffEndFor(128, 468), 128u);
  EXPECT_EQ(handoffEndFor(128, 16), 16u);
  EXPECT_EQ(handoffEndFor(128, 0), 1u);
}

TEST(StillPace, AStillOfDisplayValuesKeepsNothingBackForTheDenoiser) {
  // a still of light keeps samples back while NGX, or the denoiser's own pipelines after it, start
  EXPECT_TRUE(denoiserMayStart(true, true, true, false, false));
  EXPECT_TRUE(denoiserMayStart(true, true, false, true, true));
  EXPECT_FALSE(denoiserMayStart(true, true, false, true, false));   // started
  EXPECT_FALSE(denoiserMayStart(true, true, false, false, true));   // no NGX: it never starts
  EXPECT_FALSE(denoiserMayStart(false, true, true, false, false));  // turned off
  // Display › Time's still stopped at 32 of its 64 samples for a denoiser that never denoises it, and
  // drew empty frames flat out after them
  EXPECT_FALSE(denoiserMayStart(true, false, true, false, false));
  EXPECT_EQ(stillEndFor(kFlatStillSamples, denoiserMayStart(true, false, true, false, false), 32), kFlatStillSamples);
}

TEST(StillPace, AWaitingStillDrawsAgainOnlyWhenAFrameTakesUpTheDenoisersStart) {
  // the denoiser's pipelines come in long before NGX: no frame takes them up until NGX has started (a
  // smoke run drew thousands of frames flat out meanwhile)
  EXPECT_FALSE(takesUpDenoiserStart(false, false, true));
  EXPECT_FALSE(takesUpDenoiserStart(false, false, false));
  EXPECT_TRUE(takesUpDenoiserStart(false, true, false));  // NGX's start, taken up each frame
  EXPECT_TRUE(takesUpDenoiserStart(false, true, true));
  EXPECT_TRUE(takesUpDenoiserStart(true, false, true));  // NGX up: the pipelines are taken up next
  EXPECT_FALSE(takesUpDenoiserStart(true, false, false));
}

TEST(BlasLayout, EachEntryKnowsTheNodeThatPlacedItFirst) {
  fv::scene::RenderScene scene;
  scene.parts.resize(3);
  scene.placements = {{.part = 1, .prop = 4, .node = 7}, {.part = 0, .prop = 4, .node = 2}, {.part = 1, .prop = 4, .node = 9}};
  BlasLayout layout;
  layout.entries                    = {0, 1, 2};
  const std::vector<uint32_t> nodes = entryNodes(layout, scene);
  ASSERT_EQ(nodes.size(), 3u);
  EXPECT_EQ(nodes[0], 2u);
  EXPECT_EQ(nodes[1], 7u);  // its first placement's
  EXPECT_EQ(nodes[2], 0u);  // never placed
}
