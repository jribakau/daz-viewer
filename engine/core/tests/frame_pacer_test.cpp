#include "engine/core/frame_pacer.hpp"

#include <gtest/gtest.h>

#include <chrono>

using fv::core::FramePacer;
using namespace std::chrono_literals;

namespace {
const FramePacer::Clock::time_point kStart = FramePacer::Clock::time_point{} + 1000s;  // any moment
}  // namespace

TEST(FramePacer, WithoutALimitAFrameStartsAtOnce) {
  FramePacer pacer;
  EXPECT_EQ(pacer.limit(), 0u);
  EXPECT_EQ(pacer.nextStart(kStart), kStart);
  EXPECT_EQ(pacer.nextStart(kStart + 1ms), kStart + 1ms);
}

TEST(FramePacer, EarlyFramesWaitForTheirSlot) {
  FramePacer pacer;
  pacer.setLimit(100);
  EXPECT_EQ(pacer.nextStart(kStart), kStart);
  EXPECT_EQ(pacer.nextStart(kStart + 1ms), kStart + 10ms);
  EXPECT_EQ(pacer.nextStart(kStart + 12ms), kStart + 20ms);  // the grid, not 10 ms after asking
  EXPECT_EQ(pacer.nextStart(kStart + 20ms), kStart + 30ms);
}

TEST(FramePacer, ALateFrameStartsAtOnceAndTheGridFollowsIt) {
  FramePacer pacer;
  pacer.setLimit(100);
  pacer.nextStart(kStart);
  EXPECT_EQ(pacer.nextStart(kStart + 55ms), kStart + 55ms);  // no burst to catch up
  EXPECT_EQ(pacer.nextStart(kStart + 56ms), kStart + 65ms);
}

TEST(FramePacer, TheLimitIsKeptInItsRangeAndCanBeTurnedOff) {
  FramePacer pacer;
  pacer.setLimit(1);
  EXPECT_EQ(pacer.limit(), FramePacer::kMinLimit);
  pacer.setLimit(1'000'000);
  EXPECT_EQ(pacer.limit(), FramePacer::kMaxLimit);

  pacer.setLimit(144);  // 6,944,444.4 ns, to the nearest
  pacer.nextStart(kStart);
  EXPECT_EQ(pacer.nextStart(kStart), kStart + 6'944'444ns);

  pacer.setLimit(0);
  EXPECT_EQ(pacer.limit(), 0u);
  EXPECT_EQ(pacer.nextStart(kStart + 7ms), kStart + 7ms);
}

TEST(FramePacer, WaitingEndsNoEarlierThanAsked) {
  FramePacer pacer;
  const auto until = FramePacer::Clock::now() + 3ms;
  pacer.waitUntil(until);
  EXPECT_GE(FramePacer::Clock::now(), until);

  const auto past = FramePacer::Clock::now();
  pacer.waitUntil(past - 1s);
  EXPECT_LT(FramePacer::Clock::now() - past, 100ms);  // no wait, give or take the scheduler
}
