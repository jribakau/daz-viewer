#include "engine/render/device.hpp"

#include "engine/render/ray_reconstruction.hpp"

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <format>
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

  const VmaAllocatorCreateInfo vmaInfo{
      .flags            = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT,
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
  m_ready   = true;
  return {};
}

VkResult Device::waitIdle() const {
  std::lock_guard lock(m_queueLock);
  return vkDeviceWaitIdle(m_context.getDevice());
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
