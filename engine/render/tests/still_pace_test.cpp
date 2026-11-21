#include "engine/render/still_pace.hpp"

#include <gtest/gtest.h>

#include <algorithm>

using fv::render::StillPace;

namespace {
constexpr double kRefresh60  = 1000.0 / 60.0;
constexpr double kRefresh240 = 1000.0 / 240.0;

void gaps(StillPace& pace, double ms, size_t frames = StillPace::kGapFrames) {
  for(size_t i = 0; i < frames; ++i)
    pace.frameBegan(ms);
}

// Frames of a still traced against a display: each frame's gap is the display's refresh while its
// samples (at `sampleMs` each, plus `otherMs` of the frame's other work) fit in it, and its own length
// when they don't, as a GPU-bound vsync'd loop runs; `refreshMs` 0 is no vsync. The samples of the last.
uint32_t settle(StillPace& pace, double sampleMs, double otherMs, double refreshMs, int frames) {
  uint32_t samples = 0;
  for(int i = 0; i < frames; ++i) {
    samples = pace.samples(sampleMs, 500);
    pace.frameBegan(std::max(refreshMs, samples * sampleMs + otherMs));
  }
  return samples;
}
}  // namespace

TEST(StillPace, OneAFrameUntilBothTimesAreKnown) {
  StillPace pace;
  EXPECT_EQ(pace.samples(1.0, 500), 1u);  // no frame's gap yet
  gaps(pace, kRefresh60);
  EXPECT_EQ(pace.samples(0.0, 500), 1u);  // none of the still's samples timed yet
  EXPECT_EQ(pace.samples(1.0, 0), 0u);    // the still is done
}

TEST(StillPace, FillsAShareOfTheDisplaysFrame) {
  StillPace pace;
  gaps(pace, kRefresh60);
  EXPECT_DOUBLE_EQ(pace.frameMs(), kRefresh60);
  EXPECT_EQ(pace.samples(1.1, 500), 13u);  // 0.9 of 16.7 ms
  gaps(pace, kRefresh240);
  EXPECT_EQ(pace.samples(1.1, 500), 3u);  // 0.9 of 4.2 ms
  EXPECT_EQ(pace.samples(5.0, 500), 1u);  // a sample longer than the share: one all the same
}

TEST(StillPace, StopsAtTheStillsEndAndTheFramesMost) {
  StillPace pace;
  gaps(pace, kRefresh60);
  EXPECT_EQ(pace.samples(1.1, 5), 5u);
  EXPECT_EQ(pace.samples(0.001, 500), StillPace::kMaxFrameSamples);
}

TEST(StillPace, TheCpusRhythmAveragesOut) {
  // a frame recorded right after the last, then one two refreshes later, as the CPU runs a frame ahead
  StillPace pace;
  for(size_t i = 0; i < StillPace::kGapFrames / 2; ++i) {
    pace.frameBegan(1.2);
    pace.frameBegan(2.0 * kRefresh240 - 1.2);
  }
  EXPECT_NEAR(pace.frameMs(), kRefresh240, 1e-9);
}

TEST(StillPace, AHitchAndTheFrameCatchingUpDontMoveIt) {
  StillPace pace;
  gaps(pace, kRefresh60);
  pace.frameBegan(200.0);
  pace.frameBegan(0.5);
  EXPECT_NEAR(pace.frameMs(), kRefresh60, 1e-9);
}

TEST(StillPace, FramesTooLongForTheDisplayComeBackIntoIt) {
  // after the moving view's frames at 120 Hz, on a 240 Hz display: the frames are too long at first,
  // then fit the display's again
  StillPace pace;
  gaps(pace, 2.0 * kRefresh240);
  EXPECT_GT(pace.samples(1.1, 500), 3u);
  EXPECT_EQ(settle(pace, 1.1, 0.2, kRefresh240, 150), 3u);
  EXPECT_NEAR(pace.frameMs(), kRefresh240, 1e-9);
}

TEST(StillPace, AMoreDemandingViewTracesFewer) {
  StillPace pace;
  gaps(pace, kRefresh60);
  EXPECT_EQ(settle(pace, 1.1, 0.3, kRefresh60, 50), 13u);
  EXPECT_EQ(settle(pace, 4.4, 0.3, kRefresh60, 50), 3u);
}

TEST(StillPace, WithoutVsyncOneAFrame) {
  // the gaps are the frames' own: the GPU is as busy at one a frame, and the view answers sooner
  StillPace pace;
  gaps(pace, kRefresh60);
  EXPECT_EQ(settle(pace, 1.1, 0.1, 0.0, 300), 1u);
}
