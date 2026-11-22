#include "engine/doc/history.hpp"

#include <gtest/gtest.h>

using fv::doc::History;
using fv::doc::Scene;

namespace {

using namespace std::chrono_literals;

// A version of its own, told apart by its pointer
std::shared_ptr<const Scene> version() {
  return std::make_shared<const Scene>();
}

}  // namespace

TEST(History, UndoGoesBackAVersionAndRedoForward) {
  History    history;
  const auto first = version(), second = version(), third = version();
  EXPECT_FALSE(history.canUndo());
  EXPECT_EQ(history.undo(first), nullptr);  // nothing to undo

  history.record(first, "Move A");
  history.record(second, "Hide B");
  EXPECT_EQ(history.undoLabel(), "Hide B");
  EXPECT_EQ(history.undo(third), second);
  EXPECT_EQ(history.undoLabel(), "Move A");
  EXPECT_EQ(history.redoLabel(), "Hide B");
  EXPECT_EQ(history.undo(second), first);
  EXPECT_FALSE(history.canUndo());
  EXPECT_EQ(history.redo(first), second);
  EXPECT_EQ(history.redo(second), third);  // back where it was
  EXPECT_FALSE(history.canRedo());
  EXPECT_EQ(history.undoLabel(), "Hide B");
}

TEST(History, AnEditDropsWhatCouldBeRedone) {
  History    history;
  const auto first = version(), second = version(), other = version();
  history.record(first, "Move A");
  ASSERT_EQ(history.undo(second), first);
  EXPECT_TRUE(history.canRedo());
  history.record(first, "Hide B");  // made from the version undone to
  EXPECT_FALSE(history.canRedo());
  EXPECT_EQ(history.undo(other), first);
}

TEST(History, EditsOfAKindInQuickSuccessionAreOneStep) {
  History    history;
  const auto first = version(), second = version(), third = version(), fourth = version();
  const auto start = History::Clock::now();
  history.record(first, "Place A", "place 1", start);
  history.record(second, "Place A", "place 1", start + History::kMergeWindow / 2);  // a box's arrow held
  EXPECT_EQ(history.undo(third), first);                                            // both back at once
  EXPECT_FALSE(history.canUndo());

  // another kind, or the same a while later, or after an undo, is a step of its own
  History apart;
  apart.record(first, "Place A", "place 1", start);
  apart.record(second, "Place B", "place 2", start + 1ms);
  apart.record(third, "Place B", "place 2", start + 1ms + History::kMergeWindow + 1ms);
  EXPECT_EQ(apart.undo(fourth), third);
  EXPECT_EQ(apart.undo(third), second);
  apart.record(second, "Place A", "place 1", start + 2ms);
  EXPECT_EQ(apart.undo(fourth), second);
  // and an edit of no kind never merges
  History plain;
  plain.record(first, "Hide A", {}, start);
  plain.record(second, "Hide A", {}, start);
  EXPECT_EQ(plain.undo(third), second);
}

TEST(History, AGesturesEditsAreOneStepHoweverLongItPauses) {
  History    history;
  const auto first = version(), second = version(), third = version(), fourth = version();
  const auto start = History::Clock::now();
  history.record(first, "Set Lift", "dial 1 Lift #1", start, History::Merge::Gesture);
  history.record(second, "Set Lift", "dial 1 Lift #1", start + 2 * History::kMergeWindow, History::Merge::Gesture);
  EXPECT_EQ(history.undo(third), first);
  EXPECT_FALSE(history.canUndo());
  // the next drag is a gesture of its own, however soon it comes
  History drags;
  drags.record(first, "Set Lift", "dial 1 Lift #1", start, History::Merge::Gesture);
  drags.record(second, "Set Lift", "dial 1 Lift #2", start + 1ms, History::Merge::Gesture);
  EXPECT_EQ(drags.undo(fourth), second);
  EXPECT_EQ(drags.undo(second), first);
}

TEST(History, APatchBeyondReachesOnlyTheVersionsFarFromTheCurrent) {
  History                                   history;
  std::vector<std::shared_ptr<const Scene>> versions;
  for(int i = 0; i < 5; ++i) {
    versions.push_back(version());
    history.record(versions.back(), "Move");
  }
  auto at = version();
  ASSERT_EQ(history.undo(at), versions[4]);  // one step to redo, four to undo
  std::vector<std::shared_ptr<const Scene>> reached;
  history.patchBeyond(2, [&](const std::shared_ptr<const Scene>& v) {
    reached.push_back(v);
    return v;
  });
  EXPECT_EQ(reached, (std::vector<std::shared_ptr<const Scene>>{versions[0], versions[1]}));
}

TEST(History, KeepsTheNewestStepsOnly) {
  History                                   history;
  std::vector<std::shared_ptr<const Scene>> versions;
  for(size_t i = 0; i <= History::kMostSteps; ++i) {
    versions.push_back(version());
    history.record(versions.back(), "Move");
  }
  std::shared_ptr<const Scene> at    = version();
  size_t                       steps = 0;
  while(std::shared_ptr<const Scene> before = history.undo(at)) {
    at = before;
    ++steps;
  }
  EXPECT_EQ(steps, History::kMostSteps);
  EXPECT_EQ(at, versions[1]);  // the oldest gone
}

TEST(History, APatchReachesEveryVersionKept) {
  History    history;
  const auto first = version(), second = version(), third = version();
  history.record(first, "Move A");
  history.record(second, "Move A");
  ASSERT_EQ(history.undo(third), second);
  const auto patched = version();
  history.patch([&](const std::shared_ptr<const Scene>& v) { return v == first ? patched : v; });
  EXPECT_EQ(history.redo(second), third);
  EXPECT_EQ(history.undo(third), second);
  EXPECT_EQ(history.undo(second), patched);
}
