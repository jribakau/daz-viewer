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

TEST(History, AnEditThatLandsDuringADragBegunSinceGoesBeneathItAndTheDragStaysOneStep) {
  History    history;
  const auto first = version(), midway = version(), firstWithIt = version(), withIt = version(), last = version();
  const auto start = History::Clock::now();
  const auto asked = history.mark();  // a preset asked for, then a drag begun
  history.record(first, "Set Lift", "dial 1 Lift #1", start, History::Merge::Gesture);
  // the preset lands midway: beneath the drag, made on the version before it too
  std::shared_ptr<const Scene> rebased;
  history.recordLanded(midway, "Skin A", asked, [&](const std::shared_ptr<const Scene>& v) {
    rebased = v;
    return firstWithIt;
  });
  EXPECT_EQ(rebased, first);
  // the drag goes on, into its own step
  history.record(withIt, "Set Lift", "dial 1 Lift #1", start + 2 * History::kMergeWindow, History::Merge::Gesture);
  EXPECT_EQ(history.undoLabel(), "Set Lift");
  EXPECT_EQ(history.undo(last), firstWithIt);  // the drag whole, the preset kept
  EXPECT_EQ(history.undoLabel(), "Skin A");
  EXPECT_EQ(history.undo(firstWithIt), first);
  EXPECT_FALSE(history.canUndo());
  EXPECT_EQ(history.redo(first), firstWithIt);
  EXPECT_EQ(history.redo(firstWithIt), last);
}

TEST(History, AnEditThatLandsIsAStepOfItsOwnOnTopOtherwise) {
  const auto first = version(), second = version(), third = version(), fourth = version(), other = version();
  const auto start   = History::Clock::now();
  int        rebases = 0;
  const auto rebase  = [&](const std::shared_ptr<const Scene>&) {
    ++rebases;
    return other;
  };

  // a drag begun before it was asked for: on top, and the drag's next edit a step of its own
  History before;
  before.record(first, "Set Lift", "dial 1 Lift #1", start, History::Merge::Gesture);
  before.recordLanded(second, "Skin A", before.mark(), rebase);
  before.record(third, "Set Lift", "dial 1 Lift #1", start + 1ms, History::Merge::Gesture);
  EXPECT_EQ(before.undo(fourth), third);
  EXPECT_EQ(before.undo(third), second);
  EXPECT_EQ(before.undo(second), first);
  EXPECT_EQ(rebases, 0);

  // a step no edit joins (of no kind, or after an undo): on top
  History    plain;
  const auto asked = plain.mark();
  plain.record(first, "Hide A");
  plain.recordLanded(second, "Skin A", asked, rebase);
  EXPECT_EQ(plain.undoLabel(), "Skin A");
  History    undone;
  const auto askedBeforeUndo = undone.mark();
  undone.record(first, "Set Lift", "dial 1 Lift #1", start, History::Merge::Gesture);
  undone.record(second, "Set Lift", "dial 1 Lift #2", start, History::Merge::Gesture);
  ASSERT_EQ(undone.undo(third), second);
  undone.recordLanded(second, "Skin A", askedBeforeUndo, rebase);
  EXPECT_EQ(undone.undoLabel(), "Skin A");
  EXPECT_FALSE(undone.canRedo());
  EXPECT_EQ(rebases, 0);

  // one that can't be made on the version before the drag: on top
  History    cant;
  const auto askedFirst = cant.mark();
  cant.record(first, "Set Lift", "dial 1 Lift #1", start, History::Merge::Gesture);
  cant.recordLanded(second, "Skin A", askedFirst, [](const std::shared_ptr<const Scene>&) { return nullptr; });
  EXPECT_EQ(cant.undo(third), second);
  EXPECT_EQ(cant.undo(second), first);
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
