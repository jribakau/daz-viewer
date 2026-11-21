#pragma once

#include <algorithm>
#include <cstdint>
#include <span>

namespace fv::render {

/// A byte count's unit for the log: GB (10^9 bytes), as the GPU's tools give its memory
inline constexpr double kBytesPerGb = 1e9;
/// And MB (10^6 bytes)
inline constexpr double kBytesPerMb = 1e6;

/// The GPU's own memory (its largest device-local heap) as the OS shares it out between the programs
/// using it, through VK_EXT_memory_budget: what this process may use and what it uses, other programs'
/// use already taken out of the first. Without the extension VMA guesses: 80% of the heap, and only
/// what it allocated itself.
struct MemoryBudget {
  uint64_t heapSize = 0;      ///< the heap's whole size, bytes
  uint64_t budget   = 0;      ///< what this process may use of it now, bytes
  uint64_t usage    = 0;      ///< what this process uses of it now, bytes (everything, not only scenes)
  bool     fromOs   = false;  ///< the OS's numbers (VK_EXT_memory_budget), not VMA's guess

  /// What is left for this process, bytes: none once it uses past its budget
  uint64_t available() const { return budget > usage ? budget - usage : 0; }
};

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
/// memory for the builds, what the frames make after it (a window resized, Ray Reconstruction's
/// images and NGX's networks at the first move of the view) and other programs growing meanwhile. Past
/// the budget Windows moves memory out to the system's (a build then runs many times slower, and a
/// long one ends in a driver timeout that loses the device and disturbs every program on the GPU); a
/// sixteenth of a 16 GB GPU.
inline constexpr uint64_t kBuildHeadroom = uint64_t(1) << 30;

/// Where a scene's build finds its memory
enum class BuildRoom {
  Beside,         ///< beside everything held now: the scene drawn stays on screen while it builds
  AfterDropping,  ///< only once the scenes held now are freed: they go first, then it builds
  None,           ///< not even then: it isn't built, and the scene drawn stays
};

/// Where a build needing `need` bytes (MemoryNeed::total) finds them, with `headroom` to spare, when
/// `budget` says what this process may use and uses, and freeing the scenes held now would give back
/// `droppable` of what it uses
inline BuildRoom roomForBuild(uint64_t need, const MemoryBudget& budget, uint64_t droppable, uint64_t headroom = kBuildHeadroom) {
  const uint64_t wanted    = need + headroom;
  const uint64_t available = budget.available();
  if(wanted <= available)
    return BuildRoom::Beside;
  // what this process would use without them: never less than nothing
  const uint64_t without = budget.usage - std::min(droppable, budget.usage);
  return budget.budget > without && wanted <= budget.budget - without ? BuildRoom::AfterDropping : BuildRoom::None;
}

}  // namespace fv::render
