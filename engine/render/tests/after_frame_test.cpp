#include "engine/render/after_frame.hpp"

#include <gtest/gtest.h>

using fv::render::AfterFrame;

TEST(AfterFrame, WorkIsDueOnceItsFrameIsDoneAndStaysDueUntilDone) {
  AfterFrame after;
  EXPECT_FALSE(after.pending());
  after.arm();
  EXPECT_TRUE(after.pending());
  after.completed(100);  // a frame before it, done: not yet
  EXPECT_FALSE(after.due());
  after.submitted(12);
  after.completed(11);
  EXPECT_FALSE(after.due());
  after.completed(12);
  EXPECT_TRUE(after.due());
  // not done this frame (its answers not in): due the next too
  after.completed(13);
  EXPECT_TRUE(after.due());
  after.done();
  EXPECT_FALSE(after.pending());
}

TEST(AfterFrame, ADeviceGoneIdleLeavesItDueThoughTheTimelineStartsOver) {
  AfterFrame after;
  after.arm();
  after.submitted(5000);
  after.completed(AfterFrame::kAllDone);  // a swapchain rebuilt waited for the device
  EXPECT_TRUE(after.due());
  // the frames' timeline made anew counts from a few: the work done, nothing waits on its old values
  after.done();
  after.completed(3);
  EXPECT_FALSE(after.pending());
  // and work armed after it waits for its frames as they count now
  after.arm();
  after.submitted(4);
  after.completed(3);
  EXPECT_FALSE(after.due());
  after.completed(4);
  EXPECT_TRUE(after.due());
}

TEST(AfterFrame, AFrameSubmittedWithoutItArmedWaitsForNothing) {
  AfterFrame after;
  after.submitted(7);
  after.completed(7);
  EXPECT_FALSE(after.pending());
  after.arm();
  after.reset();
  after.submitted(8);
  after.completed(8);
  EXPECT_FALSE(after.pending());
}
