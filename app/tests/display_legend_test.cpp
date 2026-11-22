#include "app/display_legend.hpp"

#include "engine/render/shaders/display_modes.h"
#include "engine/render/shaders/still_keep.h"

#include <gtest/gtest.h>

using fv::app::DisplayLegendContent;
using fv::app::legendContent;
using fv::app::LegendFacts;
using fv::render::DisplayMode;
using fv::render::DisplayNote;
namespace io = fv::render::shaderio;

namespace {
// The facts of a Render tab as it starts: Denoise on, Keep detail 0.4, a still of 500 samples
LegendFacts factsOf(DisplayMode mode, DisplayNote note = DisplayNote::None) {
  return {.mode = mode, .note = note, .shaderClock = true, .stillDenoiser = true, .keepDetail = 0.4f, .stillSamples = 500};
}
}  // namespace

TEST(DisplayLegend, TheModesWithoutAScaleShowTheirTitleAlone) {
  // the title names the mode (DisplayMenu): nothing under it
  for(const DisplayMode mode : {DisplayMode::Shaded, DisplayMode::Clay, DisplayMode::Wire, DisplayMode::Normals,
                                DisplayMode::Material, DisplayMode::Object})
    EXPECT_TRUE(legendContent(factsOf(mode)).empty()) << int(mode);
}

TEST(DisplayLegend, ExposuresBandsSayWhatTheyStandForOnHover) {
  const DisplayLegendContent content = legendContent(factsOf(DisplayMode::Exposure));
  // crushed, the nine stops, clipped, as the old menu's legend
  ASSERT_EQ(content.bands.size(), size_t(io::kFalseColorBands + 2));
  EXPECT_EQ(content.bands.front().label, "Crush");
  EXPECT_EQ(content.bands.back().label, "Clip");
  EXPECT_EQ(content.bands[1].label, "-4");
  EXPECT_EQ(content.bands[5].label, "0");
  EXPECT_EQ(content.bands[9].label, "+4");
  // the old exposureView.ts's titles
  EXPECT_EQ(content.bands.back().tip, "The picture clips here: a channel at its top");
  EXPECT_EQ(content.bands[5].tip, "Middle grey (18%), within half a stop");
  EXPECT_EQ(content.bands[6].tip, "1 stop over middle grey");
  EXPECT_EQ(content.bands[3].tip, "2 stops under middle grey");
  EXPECT_EQ(content.bands[1].tip, "4 stops under middle grey and below");
  EXPECT_EQ(content.bands[9].tip, "4 stops over middle grey and above");
  for(const auto& band : content.bands)
    EXPECT_FALSE(band.tip.isEmpty()) << band.label.toStdString();
}

TEST(DisplayLegend, TimeSaysWhileItsShaderIsMadeAndWhenItFailed) {
  EXPECT_TRUE(legendContent(factsOf(DisplayMode::Time, DisplayNote::TimeStarting)).note.startsWith("Making"));
  const DisplayLegendContent failed = legendContent(factsOf(DisplayMode::Time, DisplayNote::TimeFailed));
  EXPECT_TRUE(failed.note.contains("couldn't be made"));
  EXPECT_TRUE(failed.note.contains("again"));  // how to try once more
  EXPECT_TRUE(failed.ramp.empty());
  LegendFacts noClock = factsOf(DisplayMode::Time);
  noClock.shaderClock = false;
  EXPECT_TRUE(legendContent(noClock).note.contains("no shader clock"));
  // drawn: its ramp and its breakdown, every line whole for the hover
  LegendFacts drawn = factsOf(DisplayMode::Time);
  drawn.time        = {{.what = "A long prop's name, longer than the column", .share = "38%", .cost = "4.1×"}};
  const DisplayLegendContent content = legendContent(drawn);
  EXPECT_FALSE(content.ramp.empty());
  EXPECT_FALSE(content.rampTip.isEmpty());
  ASSERT_EQ(content.table.size(), 1u);
  EXPECT_EQ(content.table[0].what, drawn.time[0].what);
}

TEST(DisplayLegend, SamplesSaysWhyThereIsNoMap) {
  // drawn, or the moving view's picture: its ramp from the fewest Keep detail trusts to the cap
  for(const DisplayNote note : {DisplayNote::None, DisplayNote::SamplesMoving}) {
    const DisplayLegendContent drawn = legendContent(factsOf(DisplayMode::Samples, note));
    EXPECT_FALSE(drawn.ramp.empty());
    ASSERT_EQ(drawn.rampLabels.size(), 2u);
    EXPECT_EQ(drawn.rampLabels[0], QString::number(io::kStillKeepMinSamples));
    EXPECT_EQ(drawn.rampLabels[1], "500 (cap)");
    EXPECT_TRUE(drawn.note.isEmpty());
  }
  // no denoiser running (no Ray Reconstruction, failed), or not yet: the picture, and the legend says so
  const DisplayLegendContent off = legendContent(factsOf(DisplayMode::Samples, DisplayNote::SamplesOff));
  EXPECT_TRUE(off.ramp.empty());
  EXPECT_TRUE(off.note.contains("isn't running"));
  EXPECT_TRUE(legendContent(factsOf(DisplayMode::Samples, DisplayNote::SamplesStarting)).note.contains("starting"));
  // the settings first: Denoise off, Keep detail 0, a cap no higher than the fewest trusted
  LegendFacts denoiseOff   = factsOf(DisplayMode::Samples, DisplayNote::SamplesOff);
  denoiseOff.stillDenoiser = false;
  EXPECT_TRUE(legendContent(denoiseOff).note.contains("turn on Denoise"));
  LegendFacts noKeep = factsOf(DisplayMode::Samples);
  noKeep.keepDetail  = 0.0f;
  EXPECT_TRUE(legendContent(noKeep).note.contains("Keep detail is 0"));
  LegendFacts lowCap                = factsOf(DisplayMode::Samples);
  lowCap.stillSamples               = uint32_t(io::kStillKeepMinSamples);
  const DisplayLegendContent capped = legendContent(lowCap);
  EXPECT_TRUE(capped.ramp.empty());
  EXPECT_TRUE(capped.note.contains("Raise the cap"));
}
