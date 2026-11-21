#include "engine/render/memory_budget.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

using fv::render::BuildRoom;
using fv::render::compactionOverlap;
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
  const MemoryNeed need{.buffers = 1, .blases = 2, .compaction = 4, .tlas = 8, .scratch = 16, .textures = 32};
  EXPECT_EQ(need.total(), 63u);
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

TEST(MemoryBudget, RoomInVmasBlocksIsAvailable) {
  // 8 GB budget, 7 used, 2 of them VMA's blocks with nothing in them: 3 free
  MemoryBudget budget = gpu(8, 7);
  budget.unused       = 2 * kGb;
  EXPECT_EQ(budget.taken(), 5 * kGb);
  EXPECT_EQ(budget.available(), 3 * kGb);
  EXPECT_EQ(roomForBuild(2 * kGb, budget, 0, kGb), BuildRoom::Beside);
  // room counted past what is used (a count gone stale) takes nothing below none
  budget.unused = 9 * kGb;
  EXPECT_EQ(budget.taken(), 0u);
  EXPECT_EQ(budget.available(), 8 * kGb);
}

TEST(MemoryBudget, ABlockVmaKeepsAfterTheDropStillFitsTheBuildForeseen) {
  // 8 GB budget, 7 used, 4 of them the scenes held: 3.875 GB and 1 to spare fit once they are freed,
  // with an eighth of a GB over
  const uint64_t     need   = 3 * kGb + 7 * kGb / 8;
  const MemoryBudget before = gpu(8, 7);
  ASSERT_EQ(roomForBuild(need, before, 4 * kGb, kGb), BuildRoom::AfterDropping);
  // VMA keeps a 256 MB block they emptied: used, but as room in its blocks, which the build goes into
  MemoryBudget after = gpu(8, 3);
  after.usage += kGb / 4;
  after.unused = kGb / 4;
  EXPECT_EQ(roomForBuild(need, after, 0, kGb), BuildRoom::Beside);
  // without the room counted, that block alone would refuse it, the scene drawn gone already
  after.unused = 0;
  EXPECT_EQ(roomForBuild(need, after, 0, kGb), BuildRoom::None);
}

TEST(MemoryBudget, ADiscreteGpusBudgetIsItsLargestDeviceLocalHeap) {
  // an RTX card: its VRAM, a small device-local window of it the CPU writes, and the system's memory
  const std::array<VkMemoryHeap, 3> heaps = {
      {{16 * kGb, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT}, {32 * kGb, 0}, {kGb / 4, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT}}};
  EXPECT_EQ(fv::render::budgetHeaps(heaps, false), 0b001u);
}

TEST(MemoryBudget, AnIntegratedGpusBudgetIsEveryHeap) {
  // an APU: half a GB set aside as its own, and the system's memory it shares
  const std::array<VkMemoryHeap, 2> heaps = {{{kGb / 2, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT}, {16 * kGb, 0}}};
  EXPECT_EQ(fv::render::budgetHeaps(heaps, true), 0b11u);
  EXPECT_EQ(fv::render::budgetHeaps({}, true), 0u);
}

TEST(MemoryBudget, AGbIsWhatWindowsCallsOne) {
  EXPECT_DOUBLE_EQ(double(16 * kGb) / fv::render::kBytesPerGb, 16.0);  // Task Manager's 16.0 GB
  EXPECT_DOUBLE_EQ(double(kGb) / fv::render::kBytesPerMb, 1024.0);
}

TEST(MemoryBudget, CompactionHoldsTheLargestBatchBesideItsCopies) {
  // batches close once they reach the budget: {3, 4} = 7, {2, 2, 1} = 5
  constexpr std::array<uint64_t, 5> sizes = {3, 4, 2, 2, 1};
  EXPECT_EQ(compactionOverlap(sizes, 6), 7u);
  // one BLAS larger than a batch is a batch of its own
  constexpr std::array<uint64_t, 3> large = {1, 20, 1};
  EXPECT_EQ(compactionOverlap(large, 4), 21u);  // {1, 20} reaches it only with the 20
  // everything in one batch
  EXPECT_EQ(compactionOverlap(sizes, 100), 12u);
  EXPECT_EQ(compactionOverlap({}, 100), 0u);
}
