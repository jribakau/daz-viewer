#include "app/click.hpp"

#include <gtest/gtest.h>

using fv::app::ClickOrDrag;

TEST(ClickOrDrag, APressReleasedWhereItWentDownIsAClick) {
  ClickOrDrag button;
  button.press({100.0f, 50.0f});
  EXPECT_TRUE(button.release({100.0f, 50.0f}));
}

TEST(ClickOrDrag, ATremorWithinTheSlopIsStillAClickAndMovesNothing) {
  ClickOrDrag button;
  button.press({100.0f, 50.0f});
  EXPECT_EQ(button.move({102.0f, 51.0f}), glm::vec2(0.0f));
  EXPECT_EQ(button.move({100.0f, 50.0f + ClickOrDrag::kSlop}), glm::vec2(0.0f));  // its edge
  EXPECT_FALSE(button.dragging());
  EXPECT_TRUE(button.release({103.0f, 52.0f}));
}

TEST(ClickOrDrag, PastTheSlopItIsADragThatMovesFromWhereItWentDown) {
  ClickOrDrag button;
  button.press({100.0f, 50.0f});
  EXPECT_EQ(button.move({102.0f, 50.0f}), glm::vec2(0.0f));
  EXPECT_EQ(button.move({110.0f, 50.0f}), glm::vec2(10.0f, 0.0f));  // the whole way: nothing lost
  EXPECT_TRUE(button.dragging());
  EXPECT_EQ(button.move({111.0f, 48.0f}), glm::vec2(1.0f, -2.0f));  // then a step at a time
  // back where it went down, it is still a drag: no click
  EXPECT_EQ(button.move({100.0f, 50.0f}), glm::vec2(-11.0f, 2.0f));
  EXPECT_FALSE(button.release({100.0f, 50.0f}));
  EXPECT_FALSE(button.dragging());
}

TEST(ClickOrDrag, AReleaseFarFromThePressIsNoClick) {
  ClickOrDrag button;
  button.press({0.0f, 0.0f});
  EXPECT_FALSE(button.release({20.0f, 0.0f}));  // no move came between
}

TEST(ClickOrDrag, WithTheButtonUpNothingMovesOrClicks) {
  ClickOrDrag button;
  EXPECT_EQ(button.move({50.0f, 50.0f}), glm::vec2(0.0f));
  EXPECT_FALSE(button.release({50.0f, 50.0f}));
  button.press({0.0f, 0.0f});
  EXPECT_TRUE(button.release({0.0f, 0.0f}));
  EXPECT_FALSE(button.release({0.0f, 0.0f}));  // one click a press
  EXPECT_EQ(button.move({30.0f, 0.0f}), glm::vec2(0.0f));
}
