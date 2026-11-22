#include "engine/render/frame_history.hpp"

#include <gtest/gtest.h>

using fv::render::FrameHistory;

TEST(FrameHistory, AReaderGetsTheFramesAfterItsLastLookOldestFirst) {
  FrameHistory history;
  history.add(16.0, 4.0);
  history.add(17.0, 5.0);
  const auto first = history.since(0);
  EXPECT_EQ(first.next, 2u);
  EXPECT_EQ(first.interval, (std::vector<double>{16.0, 17.0}));
  EXPECT_EQ(first.gpu, (std::vector<double>{4.0, 5.0}));
  history.add(33.0, 6.0);
  const auto second = history.since(first.next);
  EXPECT_EQ(second.next, 3u);
  EXPECT_EQ(second.interval, (std::vector<double>{33.0}));
  EXPECT_TRUE(history.since(second.next).interval.empty());
}

TEST(FrameHistory, ItKeepsTheLastFramesAndAReaderAheadOfItGetsThemAll) {
  FrameHistory history;
  for(size_t i = 0; i < FrameHistory::kKept + 10; ++i)
    history.add(double(i), 0.0);
  const auto all = history.since(0);
  ASSERT_EQ(all.interval.size(), FrameHistory::kKept);
  EXPECT_EQ(all.interval.front(), 10.0);
  EXPECT_EQ(all.interval.back(), double(FrameHistory::kKept + 9));
  // a count past its own: a history begun again (another viewport) is read from its start
  const auto again = history.since(all.next + 100);
  EXPECT_EQ(again.interval.size(), FrameHistory::kKept);
}
