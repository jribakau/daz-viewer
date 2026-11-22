#pragma once

#include <cstdint>

namespace nvvk {
class ResourceAllocator;
}

namespace fv::render {

/// The GPU's own memory as its allocator sees it: what is in use of its device-local heaps and what
/// they allow (VMA's budget: the driver's, with VK_EXT_memory_budget, else most of the heaps' size)
struct GpuMemory {
  uint64_t usedBytes   = 0;
  uint64_t budgetBytes = 0;
};

/// The device-local heaps' use and budget, summed; any thread
GpuMemory gpuMemory(const nvvk::ResourceAllocator& allocator);

}  // namespace fv::render
