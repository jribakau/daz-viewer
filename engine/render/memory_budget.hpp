#pragma once

#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <cstdint>
#include <span>

namespace fv::render {

/// A byte count's unit for the log and the user: GB as Windows gives the GPU's memory (Task Manager,
/// the driver's panel): 2^30 bytes, so a 16 GB card reads 16
inline constexpr double kBytesPerGb = double(uint64_t(1) << 30);
/// And MB, likewise 2^20 bytes
inline constexpr double kBytesPerMb = double(uint64_t(1) << 20);

/// The GPU's memory a scene is put in (budgetHeaps) as the OS shares it out between the programs using
/// it, through VK_EXT_memory_budget: what this process may use and what it uses, other programs' use
/// already taken out of the first. Without the extension VMA guesses: 80% of each heap, and only what
/// it allocated itself.
struct MemoryBudget {
  uint64_t heapSize = 0;  ///< the heaps' whole size, bytes
  uint64_t budget   = 0;  ///< what this process may use of them now, bytes
  uint64_t usage    = 0;  ///< what this process uses of them now, bytes (everything, not only scenes)
  /// Of `usage`, what VMA holds in its blocks with nothing in it, bytes: the next allocations go there
  /// first. A block VMA keeps once it empties, and the room a freed allocation leaves in a block still
  /// used, count in `usage` as long as VMA holds them.
  uint64_t unused = 0;
  bool     fromOs = false;  ///< the OS's numbers (VK_EXT_memory_budget), not VMA's guess

  /// What this process uses that a new allocation can't take, bytes: `usage` but for VMA's room
  uint64_t taken() const { return usage - std::min(unused, usage); }
  /// What is left for this process, bytes: none once it takes past its budget
  uint64_t available() const { return budget > taken() ? budget - taken() : 0; }
};

/// The heaps a scene's buffers and images are put in, which its build's memory check counts
/// (MemoryBudget), as a mask of their indices in `heaps`. A discrete GPU's own memory: its largest
/// device-local heap, past whose budget Windows moves memory out to the system's. An integrated GPU's
/// every heap: its memory is the system's, its device-local heap only the part set aside for it (half a
/// GB, say), and VMA puts what doesn't fit there in the others, as fast to it.
/// @param integrated the GPU is VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU
inline uint32_t budgetHeaps(std::span<const VkMemoryHeap> heaps, bool integrated) {
  uint32_t     mask    = 0;
  VkDeviceSize largest = 0;
  for(uint32_t heap = 0; heap < heaps.size(); ++heap)
    if(integrated)
      mask |= uint32_t(1) << heap;
    else if((heaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0 && heaps[heap].size > largest) {
      largest = heaps[heap].size;
      mask    = uint32_t(1) << heap;
    }
  return mask;
}

/// What a scene takes of the GPU's memory while it is built, by what holds it, bytes: the most it holds
/// at once, which is more than it keeps
struct MemoryNeed {
  uint64_t buffers = 0;  ///< the geometry, the tables, the TLAS's instances, the settling strands'
  uint64_t blases  = 0;  ///< every BLAS as built, before any is compacted
  /// The BLASes of the batch being compacted, as built, beside their compacted copies: what compacting
  /// holds past `blases` at worst (compactionOverlap)
  uint64_t compaction = 0;
  uint64_t tlas       = 0;
  uint64_t scratch    = 0;  ///< the builds' scratch: a compacted batch's and the TLAS's
  uint64_t textures   = 0;  ///< the images made anew; none when it takes a scene before's

  uint64_t total() const { return buffers + blases + compaction + tlas + scratch + textures; }
};

/// What compacting BLASes in batches holds past what they take as built, at worst: a batch's BLASes,
/// built, beside the compacted copies they are copied into, before they are freed. A batch takes BLASes
/// in order until their bytes reach `batchBytes` (nvvk::AccelerationStructureBuilder::cmdCreateBlas's
/// budget), so it is at most `batchBytes` and one BLAS more; its copies are no larger than it is.
/// @param sizes each BLAS's bytes as built, in the order they are built
inline uint64_t compactionOverlap(std::span<const uint64_t> sizes, uint64_t batchBytes) {
  uint64_t largest = 0, batch = 0;
  for(const uint64_t size : sizes) {
    batch += size;
    largest = std::max(largest, batch);
    if(batch >= batchBytes)
      batch = 0;
  }
  return largest;
}

/// Room kept free past what a build needs, bytes: VMA's blocks only partly filled, the driver's own
/// memory for the builds, NGX's networks (made at the first move of the view, and as the still
/// denoiser comes up), the frames' images made again for a window grown meanwhile (those for its size
/// now are counted apart: Renderer::imagesToCome) and other programs growing meanwhile. Past the budget
/// Windows moves memory out to the system's (a build then runs many times slower, and a long one ends in
/// a driver timeout that loses the device and disturbs every program on the GPU); a sixteenth of a
/// 16 GB GPU.
inline constexpr uint64_t kBuildHeadroom = uint64_t(1) << 30;

/// Where a scene's build finds its memory
enum class BuildRoom {
  Beside,         ///< beside everything held now: the scene drawn stays on screen while it builds
  AfterDropping,  ///< only once the scenes held now are freed: they go first, then it builds
  None,           ///< not even then: it isn't built, and the scene drawn stays
};

/// Where a build needing `need` bytes (MemoryNeed::total) finds them, with `headroom` to spare, when
/// `budget` says what this process may use and takes, and freeing the scenes held now would give back
/// `droppable` of what it takes
inline BuildRoom roomForBuild(uint64_t need, const MemoryBudget& budget, uint64_t droppable, uint64_t headroom = kBuildHeadroom) {
  const uint64_t wanted = need + headroom;
  if(wanted <= budget.available())
    return BuildRoom::Beside;
  // what this process would take without them: never less than nothing. VMA may keep a block they
  // empty, but as room (`unused`): what they free comes off what is taken whole.
  const uint64_t taken   = budget.taken();
  const uint64_t without = taken - std::min(droppable, taken);
  return budget.budget > without && wanted <= budget.budget - without ? BuildRoom::AfterDropping : BuildRoom::None;
}

}  // namespace fv::render
