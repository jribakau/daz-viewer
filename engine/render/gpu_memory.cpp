#include "engine/render/gpu_memory.hpp"

#include <nvvk/resource_allocator.hpp>

#include <array>

namespace fv::render {

GpuMemory gpuMemory(const nvvk::ResourceAllocator& allocator) {
  const VmaAllocator vma = allocator;
  if(!vma)
    return {};
  const VkPhysicalDeviceMemoryProperties* properties = nullptr;
  vmaGetMemoryProperties(vma, &properties);
  std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
  vmaGetHeapBudgets(vma, budgets.data());
  GpuMemory out;
  for(uint32_t heap = 0; properties && heap < properties->memoryHeapCount; ++heap)
    if(properties->memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
      out.usedBytes += budgets[heap].usage;
      out.budgetBytes += budgets[heap].budget;
    }
  return out;
}

}  // namespace fv::render
