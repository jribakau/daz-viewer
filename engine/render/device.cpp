#include "engine/render/device.hpp"

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

namespace fv::render {

std::string Device::init(const Options& options)
{
  nvvk::ContextInitInfo info{
      .queues                 = {VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT},
      .applicationName        = "Figure Viewer",
      .apiVersion             = VK_API_VERSION_1_4,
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

  if(const VkResult result = m_context.init(info); result != VK_SUCCESS)
  {
    m_context.deinit();
    return std::string("No Vulkan 1.4 GPU with ray tracing could be set up (") + string_VkResult(result)
           + "). Figure Viewer needs an NVIDIA RTX GPU with a current driver.";
  }

  VkPhysicalDeviceProperties properties{};
  vkGetPhysicalDeviceProperties(m_context.getPhysicalDevice(), &properties);
  m_gpuName = properties.deviceName;
  m_ready   = true;
  return {};
}

void Device::deinit()
{
  if(!m_ready)
    return;
  m_context.deinit();
  m_ready = false;
}

}  // namespace fv::render
