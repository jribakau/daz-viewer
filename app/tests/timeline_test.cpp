// The Animation tab's timeline: frames and their times, the key strip's places, and a sequence's files
#include "app/timeline.hpp"

#include <gtest/gtest.h>

using namespace fv::app;

TEST(Timeline, AFrameIsTheNearestAtItsRateAndASequenceOfALoopLeavesItsLastFrameOut) {
  EXPECT_EQ(frameAt(1.0f, 30.0f), 30);
  EXPECT_EQ(frameAt(0.049f, 30.0f), 1);
  EXPECT_FLOAT_EQ(onFrame(0.049f, 30.0f), 1.0f / 30.0f);
  EXPECT_EQ(frameTimes(-2, 2, 24.0f), (std::vector<float>{0.0f, 1.0f / 24.0f, 2.0f / 24.0f}));
  EXPECT_TRUE(frameTimes(5, 4, 24.0f).empty());
  // two seconds at 12 fps: 24 frames of a loop (its end is its start again), 25 of one that stops
  EXPECT_EQ(lastFrame(2.0f, 12.0f, true), 23);
  EXPECT_EQ(lastFrame(2.0f, 12.0f, false), 24);
  EXPECT_EQ(lastFrame(0.0f, 12.0f, true), 0);
  EXPECT_EQ(timeText(1.25f, 24.0f), QStringLiteral("1.25 s · frame 30"));
}

TEST(Timeline, TheStripsPlacesGoBothWaysAndAKeyIsFoundNearOrEitherSide) {
  EXPECT_EQ(xOfTime(0.0f, 4.0f, 101), 0);
  EXPECT_EQ(xOfTime(2.0f, 4.0f, 101), 50);
  EXPECT_EQ(xOfTime(9.0f, 4.0f, 101), 100);  // held to the strip
  EXPECT_EQ(xOfTime(1.0f, 0.0f, 101), 0);    // a timeline of nothing
  EXPECT_FLOAT_EQ(timeOfX(25, 4.0f, 101), 1.0f);
  EXPECT_FLOAT_EQ(timeOfX(-5, 4.0f, 101), 0.0f);
  const std::vector<float> keys{0.5f, 1.0f, 2.0f};
  EXPECT_EQ(keyNear(keys, 0.9f, 0.2f), 1.0f);
  EXPECT_FALSE(keyNear(keys, 1.5f, 0.2f));
  EXPECT_EQ(keyBefore(keys, 1.0f), 0.5f);  // not the one it is on
  EXPECT_EQ(keyAfter(keys, 1.0f), 2.0f);
  EXPECT_FALSE(keyBefore(keys, 0.5f));
  EXPECT_FALSE(keyAfter(keys, 2.0f));
}

TEST(Timeline, AFramesFileIsNumberedFromOneInFourDigitsAtLeast) {
  EXPECT_EQ(frameFile(QStringLiteral("C:/out"), QStringLiteral("walk"), 0, 24, QStringLiteral("png")),
            QStringLiteral("C:/out/walk_0001.png"));
  EXPECT_EQ(frameFile(QStringLiteral("C:/out"), QStringLiteral("walk"), 11999, 12000, QStringLiteral("exr")),
            QStringLiteral("C:/out/walk_12000.exr"));
}
