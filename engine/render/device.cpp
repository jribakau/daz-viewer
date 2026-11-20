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

  if(const VkResult result = m_context.init(info); result != VK_SUCCESS)
  {
    m_context.deinit();
    return std::string("No Vulkan 1.4 GPU could be set up (") + string_VkResult(result)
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
