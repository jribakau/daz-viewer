#include "engine/render/pixel_times.hpp"
#include "engine/render/shaders/display_modes.h"

#include <gtest/gtest.h>

#include <vector>

using namespace fv::render;
namespace io = fv::render::shaderio;

namespace {
// Sums as a frame leaves them: `units` (the clock's ticks shifted down) and `samples` in `slot`
void put(std::vector<uint32_t>& sums, uint32_t slot, uint64_t units, uint32_t samples) {
  const size_t at = size_t(slot) * io::kPixelTimeWords;
  if(sums.size() < at + io::kPixelTimeWords)
    sums.resize(at + io::kPixelTimeWords, 0);
  sums[at]     = uint32_t(units);
  sums[at + 1] = uint32_t(units >> 32);
  sums[at + 2] = samples;
}
}  // namespace

TEST(PixelTimes, AReadingTakesBackTheShiftAndTheCarry) {
  std::vector<uint32_t> sums;
  put(sums, io::kPixelTimeSky, 100, 10);
  put(sums, io::kPixelTimeProp + 3, (uint64_t(1) << 32) + 5, 1000);  // its low half carried over
  const PixelTimeReading reading = readPixelTimes(sums);
  ASSERT_EQ(reading.taken.size(), 2u);  // the empty slots between are left out
  EXPECT_EQ(reading.taken[0].ticks, 100u << io::kPixelTimeUnitShift);
  EXPECT_EQ(reading.taken[1].slot, io::kPixelTimeProp + 3);
  EXPECT_EQ(reading.taken[1].ticks, ((uint64_t(1) << 32) + 5) << io::kPixelTimeUnitShift);
  EXPECT_EQ(reading.samples, 1010u);
  EXPECT_FLOAT_EQ(reading.scale(), float(double(reading.samples) / double(reading.ticks)));
  EXPECT_FLOAT_EQ(PixelTimeReading{}.scale(), 0.0f);
}

TEST(PixelTimes, TheBreakdownListsTheDearestFirstAndSumsTheRest) {
  std::vector<uint32_t> sums;
  put(sums, io::kPixelTimeSky, 100, 100);  // cheap: a tenth of the frame's time from half its samples
  put(sums, io::kPixelTimeGround, 300, 50);
  put(sums, io::kPixelTimeProp + 1, 500, 40);  // dear
  put(sums, io::kPixelTimeProp + 2, 50, 5);
  put(sums, io::kPixelTimeOther, 50, 5);  // a prop past the slots: the rest's
  const PixelTimeReading            reading = readPixelTimes(sums);
  const std::vector<PixelTimeShare> shares  = reading.shares(2);
  ASSERT_EQ(shares.size(), 3u);
  EXPECT_EQ(shares[0].kind, PixelTimeKind::Prop);
  EXPECT_EQ(shares[0].prop, 1u);
  EXPECT_NEAR(shares[0].share, 0.5, 1e-9);
  // its samples' cost against the frame's average sample: 500 / 40 against 1000 / 200
  EXPECT_NEAR(shares[0].cost, 2.5, 1e-9);
  EXPECT_EQ(shares[1].kind, PixelTimeKind::Ground);
  EXPECT_EQ(shares[2].kind, PixelTimeKind::Rest);  // the sky, the second prop and the other
  EXPECT_NEAR(shares[2].share, 0.2, 1e-9);
  EXPECT_EQ(shares[2].samples, 110u);
  double total = 0.0;
  for(const PixelTimeShare& share : shares)
    total += share.share;
  EXPECT_NEAR(total, 1.0, 1e-9);
  // room for all: no rest but the other's
  EXPECT_EQ(reading.shares(10).back().kind, PixelTimeKind::Rest);
  EXPECT_EQ(reading.shares(10).size(), 5u);
}
