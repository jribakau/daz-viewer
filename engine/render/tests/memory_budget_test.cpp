#include "engine/render/memory_budget.hpp"

#include <gtest/gtest.h>

#include <cstdint>

using fv::render::BuildRoom;
using fv::render::MemoryBudget;
using fv::render::MemoryNeed;
using fv::render::roomForBuild;

namespace {
constexpr uint64_t kGb = uint64_t(1) << 30;

// A 16 GB GPU of which the system lets this process use `budget` GB, `usage` GB of it used
MemoryBudget gpu(uint64_t budget, uint64_t usage) {
  return {.heapSize = 16 * kGb, .budget = budget * kGb, .usage = usage * kGb, .fromOs = true};
}
}  // namespace

TEST(MemoryBudget, ANeedIsEverythingItHoldsAtOnce) {
  const MemoryNeed need{.buffers = 1, .blases = 2, .tlas = 8, .scratch = 16, .textures = 32};
  EXPECT_EQ(need.total(), 59u);
  EXPECT_EQ(MemoryNeed{}.total(), 0u);
}

TEST(MemoryBudget, WhatIsAvailableIsNoneOnceUsagePassesTheBudget) {
  EXPECT_EQ(gpu(8, 3).available(), 5 * kGb);
  EXPECT_EQ(gpu(8, 8).available(), 0u);
  EXPECT_EQ(gpu(8, 9).available(), 0u);
}

TEST(MemoryBudget, ABuildThatFitsBesideWhatIsHeldKeepsTheSceneDrawn) {
  // 8 GB budget, 3 used: 5 free for 3 and 1 to spare
  EXPECT_EQ(roomForBuild(3 * kGb, gpu(8, 3), 2 * kGb, kGb), BuildRoom::Beside);
  // exactly enough, headroom and all
  EXPECT_EQ(roomForBuild(4 * kGb, gpu(8, 3), 2 * kGb, kGb), BuildRoom::Beside);
}

TEST(MemoryBudget, ABuildThatFitsOnlyAloneFreesTheSceneDrawnFirst) {
  // 8 GB budget, 7 used, 4 of them the scenes held: 5 free without them
  EXPECT_EQ(roomForBuild(3 * kGb, gpu(8, 7), 4 * kGb, kGb), BuildRoom::AfterDropping);
  EXPECT_EQ(roomForBuild(4 * kGb, gpu(8, 7), 4 * kGb, kGb), BuildRoom::AfterDropping);
  // already past its budget: freeing brings it back under
  EXPECT_EQ(roomForBuild(2 * kGb, gpu(6, 7), 5 * kGb, kGb), BuildRoom::AfterDropping);
}

TEST(MemoryBudget, ABuildThatWontFitEvenAloneIsRefused) {
  EXPECT_EQ(roomForBuild(5 * kGb, gpu(8, 7), 4 * kGb, kGb), BuildRoom::None);
  EXPECT_EQ(roomForBuild(3 * kGb, gpu(8, 7), 0, kGb), BuildRoom::None);  // nothing to free
  // the headroom is what tips it
  EXPECT_EQ(roomForBuild(4 * kGb, gpu(8, 3), 0, 2 * kGb), BuildRoom::None);
  // a budget the process can't get under even with nothing of its scenes
  EXPECT_EQ(roomForBuild(kGb, gpu(2, 9), 6 * kGb, kGb), BuildRoom::None);
}

TEST(MemoryBudget, FreeingMoreThanIsUsedFreesWhatIsUsed) {
  // the scenes' bytes counted past what the OS says is used (another heap, a count gone stale)
  EXPECT_EQ(roomForBuild(7 * kGb, gpu(8, 3), 5 * kGb, kGb), BuildRoom::AfterDropping);
  EXPECT_EQ(roomForBuild(8 * kGb, gpu(8, 3), 5 * kGb, kGb), BuildRoom::None);
}
