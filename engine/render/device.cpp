#include "engine/render/device.hpp"

#include "engine/render/ray_reconstruction.hpp"

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <array>
#include <format>
#include <span>
#include <string_view>
#include <vector>

namespace fv::render {

std::string Device::init(const Options& options) {
  nvvk::ContextInitInfo info{
      // the render thread's, and one for building scenes beside it (see uploadQueue)
      .queues          = {VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT, VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT},
      .applicationName = "Figure Viewer",
      .apiVersion      = VK_API_VERSION_1_4,
      .enableValidationLayers = options.validation,
  };
  nvvk::addSurfaceExtensions(info.instanceExtensions, &info.deviceExtensions);
  // the validation layer reports through it, and objects get their debug names with it
  info.instanceExtensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);

  // Ray tracing: acceleration structures, and rays traced from any shader (ray queries). Required:
  // the renderer has no path without them. nvvk turns on every feature the GPU offers in these.
  VkPhysicalDeviceAccelerationStructureFeaturesKHR accelerationStructure{
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
  VkPhysicalDeviceRayQueryFeaturesKHR rayQuery{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
  info.deviceExtensions.push_back({.extensionName = VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, .feature = &accelerationStructure});
  info.deviceExtensions.push_back({.extensionName = VK_KHR_RAY_QUERY_EXTENSION_NAME, .feature = &rayQuery});
  info.deviceExtensions.push_back({.extensionName = VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME});
  // The OS's share of the GPU's memory for this process, other programs' use taken out (memoryBudget):
  // what a scene's build checks it has room in. Not required: VMA guesses without it.
  info.deviceExtensions.push_back({.extensionName = VK_EXT_MEMORY_BUDGET_EXTENSION_NAME, .required = false});
  // Display › Time's clock (shaderClock): a GPU without it has no Time view
  VkPhysicalDeviceShaderClockFeaturesKHR clock{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_CLOCK_FEATURES_KHR};
  info.deviceExtensions.push_back({.extensionName = VK_KHR_SHADER_CLOCK_EXTENSION_NAME, .feature = &clock, .required = false});

  // DLSS Ray Reconstruction's, as NGX names them: never required, so a GPU without them still gets a
  // device, and Ray Reconstruction then says it isn't available. nvvk requires every instance extension
  // it is given: only those the loader has go in.
  std::vector<VkExtensionProperties> loaderHas;
  if(volkInitialize() == VK_SUCCESS) {
    uint32_t count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
    loaderHas.resize(count);
    vkEnumerateInstanceExtensionProperties(nullptr, &count, loaderHas.data());
    loaderHas.resize(count);
  }
  m_rrInstanceExtensions = RayReconstruction::instanceExtensions();
  for(const std::string& name : m_rrInstanceExtensions)
    if(std::ranges::any_of(loaderHas, [&](const VkExtensionProperties& has) { return name == has.extensionName; })
       && std::ranges::none_of(info.instanceExtensions, [&](const char* had) { return name == had; }))
      info.instanceExtensions.push_back(name.c_str());
  // a swapchain in an HDR colour space (scRGB, HDR10: the viewport's HDR output), where the loader has it
  const std::string_view colorSpaces = VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME;
  if(std::ranges::any_of(loaderHas, [&](const VkExtensionProperties& has) { return colorSpaces == has.extensionName; })
     && std::ranges::none_of(info.instanceExtensions, [&](const char* had) { return colorSpaces == had; }))
    info.instanceExtensions.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
  for(const char* name : RayReconstruction::deviceExtensions())
    if(std::ranges::none_of(info.deviceExtensions,
                            [&](const nvvk::ExtensionInfo& had) { return std::string_view(name) == had.extensionName; }))
      info.deviceExtensions.push_back({.extensionName = name, .required = false});

  if(const VkResult result = m_context.init(info); result != VK_SUCCESS) {
    m_context.deinit();
    return std::string("No Vulkan 1.4 GPU with ray tracing could be set up (") + string_VkResult(result)
           + "). Figure Viewer needs an NVIDIA RTX GPU with a current driver.";
  }

  // nvvk takes the second queue from another family when the first has no more; not ours to use
  const nvvk::QueueInfo& upload = m_context.getQueueInfo(1);
  m_uploadQueue                 = upload.familyIndex == queue().familyIndex ? &upload : nullptr;

  m_budgetFromOs = m_context.hasExtensionEnabled(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
  m_shaderClock = m_context.hasExtensionEnabled(VK_KHR_SHADER_CLOCK_EXTENSION_NAME) && clock.shaderDeviceClock == VK_TRUE;
  m_hdrColorSpaces = std::ranges::any_of(info.instanceExtensions, [&](const char* name) { return colorSpaces == name; });
  const VmaAllocatorCreateInfo vmaInfo{
      .flags            = VmaAllocatorCreateFlags(VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT
                                                  | (m_budgetFromOs ? VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT : 0)),
      .physicalDevice   = m_context.getPhysicalDevice(),
      .device           = m_context.getDevice(),
      .instance         = m_context.getInstance(),
      .vulkanApiVersion = VK_API_VERSION_1_4,
  };
  if(const VkResult result = m_alloc.init(vmaInfo); result != VK_SUCCESS) {
    m_context.deinit();
    return std::format("The GPU memory allocator could not be set up ({}).", string_VkResult(result));
  }

  VkPhysicalDeviceProperties properties{};
  vkGetPhysicalDeviceProperties(m_context.getPhysicalDevice(), &properties);
  m_gpuName = properties.deviceName;

  // the memory a scene is put in: a discrete GPU's own, an integrated one's every heap (budgetHeaps)
  VkPhysicalDeviceMemoryProperties memory{};
  vkGetPhysicalDeviceMemoryProperties(m_context.getPhysicalDevice(), &memory);
  m_budgetHeaps    = budgetHeaps(std::span(memory.memoryHeaps, memory.memoryHeapCount),
                                 properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
  m_budgetHeapSize = 0;
  for(uint32_t heap = 0; heap < memory.memoryHeapCount; ++heap)
    if((m_budgetHeaps >> heap & 1) != 0)
      m_budgetHeapSize += memory.memoryHeaps[heap].size;
  m_ready = true;
  return {};
}

VkResult Device::waitIdle() const {
  std::lock_guard lock(m_queueLock);
  return vkDeviceWaitIdle(m_context.getDevice());
}

MemoryBudget Device::memoryBudget() const {
  // VMA refreshes the OS's numbers only now and then, and estimates from its own allocations between:
  // a new frame index makes it ask the OS now
  vmaSetCurrentFrameIndex(m_alloc, m_budgetLooks.fetch_add(1, std::memory_order_relaxed) + 1);
  std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> heaps{};
  vmaGetHeapBudgets(m_alloc, heaps.data());
  MemoryBudget budget{.heapSize = m_budgetHeapSize, .fromOs = m_budgetFromOs};
  for(uint32_t heap = 0; heap < VK_MAX_MEMORY_HEAPS; ++heap)
    if((m_budgetHeaps >> heap & 1) != 0) {
      budget.budget += heaps[heap].budget;
      budget.usage += heaps[heap].usage;
      // its blocks' bytes with no allocation in them: one kept once it empties, a freed one's room. Two
      // counts read apart while another thread allocates may cross: none then
      const VmaStatistics& vma = heaps[heap].statistics;
      budget.unused += vma.blockBytes > vma.allocationBytes ? vma.blockBytes - vma.allocationBytes : 0;
    }
  return budget;
}

void Device::deinit() {
  if(!m_ready)
    return;
  m_alloc.deinit();
  m_context.deinit();
  m_uploadQueue = nullptr;
  m_ready       = false;
}

}  // namespace fv::render
