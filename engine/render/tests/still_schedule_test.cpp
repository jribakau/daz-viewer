#include "engine/render/still_schedule.hpp"

#include <gtest/gtest.h>

#include <vector>

using fv::render::StillSchedule;

namespace {
// A still of `perFrame` samples a frame up to `maxSamples` (the last frame only what is missing): the
// samples of each image denoised, as the renderer schedules them, the frame reaching the cap final
std::vector<uint32_t> runStill(StillSchedule& schedule, uint32_t perFrame, uint32_t maxSamples, uint32_t interval, uint32_t handoffEnd = 0) {
  std::vector<uint32_t> denoised;
  for(uint32_t samples = 0; samples < maxSamples;) {
    samples = std::min(samples + perFrame, maxSamples);
    if(schedule.isDue(samples, interval, samples >= maxSamples, handoffEnd, maxSamples)) {
      schedule.markDenoised(samples);
      denoised.push_back(samples);
    }
  }
  return denoised;
}
}  // namespace

TEST(StillSchedule, DenoisesAtMultiplesAndTheFinalImage) {
  StillSchedule schedule;
  // 3 samples a frame: 3, 6, 9, 10. Multiples of 4 fall inside the frames to 6 and to 9; 10 is the cap.
  EXPECT_EQ(runStill(schedule, 3, 10, 4), (std::vector<uint32_t>{6, 9, 10}));
}

TEST(StillSchedule, AFinalImageOnAMultipleIsDenoisedOnce) {
  StillSchedule schedule;
  EXPECT_EQ(runStill(schedule, 1, 8, 4), (std::vector<uint32_t>{4, 8}));
}

TEST(StillSchedule, AHandoffDenoisesWhenTheSamplesDouble) {
  // a hand-off ending at 64: each doubling from 4, 64 itself, then steps of the interval
  StillSchedule schedule;
  EXPECT_EQ(runStill(schedule, 1, 200, 50, 64), (std::vector<uint32_t>{4, 8, 16, 32, 64, 114, 200}));
}

TEST(StillSchedule, TheOldAppsStillDenoisesTenTimes) {
  // its 32-sample hand-off, an interval of 8, 128 samples: the step grows by a quarter of the samples
  // past 32, and 120 is within a step of the cap, so the final image is the next
  StillSchedule schedule;
  EXPECT_EQ(runStill(schedule, 1, 128, 8, 32), (std::vector<uint32_t>{4, 8, 16, 32, 40, 50, 62, 77, 96, 128}));
}

TEST(StillSchedule, TheStepGrowsWithTheSamples) {
  // 500 samples: each denoise past the hand-off is at least an interval and a quarter of the samples
  // after the last, none is within a step of the cap, and the last is the final image
  StillSchedule               schedule;
  const std::vector<uint32_t> denoised = runStill(schedule, 1, 500, 8, 32);
  ASSERT_GE(denoised.size(), 2u);
  EXPECT_EQ(denoised.back(), 500u);
  for(size_t i = 1; i + 1 < denoised.size(); ++i)
    if(denoised[i - 1] >= 32) {
      EXPECT_GE(denoised[i] - denoised[i - 1], std::max(8u, denoised[i - 1] / 4)) << denoised[i];
      EXPECT_GE(500 - denoised[i], std::max(8u, denoised[i] / 4)) << denoised[i];
    }
  EXPECT_LE(denoised.size(), 20u);
}

TEST(StillSchedule, AShortHandoffEndsWithItsFirstDenoise) {
  // a hand-off shorter than the first denoise (a cap of 2): the end itself
  StillSchedule schedule;
  EXPECT_EQ(runStill(schedule, 1, 2, 8, 2), (std::vector<uint32_t>{2}));
}

TEST(StillSchedule, TheScheduleStartsOverWithTheStill) {
  StillSchedule schedule;
  EXPECT_EQ(runStill(schedule, 1, 10, 50, 8), (std::vector<uint32_t>{4, 8, 10}));
  EXPECT_EQ(runStill(schedule, 1, 10, 50, 8), (std::vector<uint32_t>{4, 8, 10}));
}

TEST(StillSchedule, ANewNetworkDenoisesAgain) {
  // denoised at 8: 12 isn't the next multiple; with no denoise holding, it is the first
  StillSchedule schedule;
  ASSERT_TRUE(schedule.isDue(8, 8));
  schedule.markDenoised(8);
  EXPECT_FALSE(schedule.isDue(12, 8));
  schedule.forget();
  EXPECT_TRUE(schedule.isDue(12, 8));
}
