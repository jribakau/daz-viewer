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

TEST(PixelTimes, ReadingsAddSlotBySlot) {
  std::vector<uint32_t> first, second;
  put(first, io::kPixelTimeSky, 100, 10);
  put(first, io::kPixelTimeProp + 1, 300, 30);
  put(second, io::kPixelTimeGround, 50, 5);
  put(second, io::kPixelTimeProp + 1, 100, 10);
  PixelTimeReading sum  = readPixelTimes(first);
  sum.dispatches        = 2;
  PixelTimeReading more = readPixelTimes(second);
  more.dispatches       = 1;
  sum.add(more);
  ASSERT_EQ(sum.taken.size(), 3u);  // in slot order, the prop's summed
  EXPECT_EQ(sum.taken[0].slot, io::kPixelTimeSky);
  EXPECT_EQ(sum.taken[1].slot, io::kPixelTimeGround);
  EXPECT_EQ(sum.taken[2].slot, io::kPixelTimeProp + 1);
  EXPECT_EQ(sum.taken[2].samples, 40u);
  EXPECT_EQ(sum.taken[2].ticks, 400u << io::kPixelTimeUnitShift);
  EXPECT_EQ(sum.samples, 55u);
  EXPECT_EQ(sum.ticks, 550u << io::kPixelTimeUnitShift);
  EXPECT_EQ(sum.dispatches, 3u);
}

// A large picture traced a band of rows a dispatch: its colours are against the whole picture's average,
// not a band's, nor the breakdown one band's
TEST(PixelTimes, ALargePicturesBandsAreSummedUntilTheyHoldTheWholePicture) {
  // three bands: the sky's cheap, the figure's dear
  const auto band = [](uint32_t slot, uint64_t units, uint32_t samples, uint32_t dispatches) {
    std::vector<uint32_t> sums;
    put(sums, slot, units, samples);
    PixelTimeReading reading = readPixelTimes(sums);
    reading.dispatches       = dispatches;
    return reading;
  };
  PixelTimeSweep sweep;
  EXPECT_FALSE(sweep.add(band(io::kPixelTimeSky, 100, 100, 1), 3));
  EXPECT_FALSE(sweep.add(band(io::kPixelTimeProp + 1, 1000, 100, 1), 3));
  const std::optional<PixelTimeReading> whole = sweep.add(band(io::kPixelTimeGround, 400, 100, 1), 3);
  ASSERT_TRUE(whole);
  EXPECT_EQ(whole->samples, 300u);
  EXPECT_EQ(whole->taken.size(), 3u);
  EXPECT_FLOAT_EQ(whole->scale(), float(300.0 / double(1500u << io::kPixelTimeUnitShift)));
  // a frame that traces more than the bands left gives the whole at once; then it starts over
  EXPECT_FALSE(sweep.add(band(io::kPixelTimeSky, 100, 100, 2), 3));
  EXPECT_TRUE(sweep.add(band(io::kPixelTimeSky, 100, 100, 2), 3));
  EXPECT_FALSE(sweep.add(band(io::kPixelTimeSky, 100, 100, 1), 3));
  // another size: what was summed of the one before is dropped
  EXPECT_FALSE(sweep.add(band(io::kPixelTimeSky, 100, 100, 1), 2));
  const std::optional<PixelTimeReading> other = sweep.add(band(io::kPixelTimeSky, 100, 100, 1), 2);
  ASSERT_TRUE(other);
  EXPECT_EQ(other->samples, 200u);
  // a picture traced whole: every frame's reading as it comes
  const std::optional<PixelTimeReading> frame = sweep.add(band(io::kPixelTimeSky, 100, 100, 1), 1);
  ASSERT_TRUE(frame);
  EXPECT_EQ(frame->samples, 100u);
}
