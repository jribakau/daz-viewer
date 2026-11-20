#include "engine/render/environment.hpp"

#include "engine/render/device.hpp"

#include <nvvk/commands.hpp>
#include <nvvk/mipmaps.hpp>
#include <nvvk/staging.hpp>

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <format>
#include <mutex>

namespace fv::render {

namespace {
constexpr VkFormat kFormat = VK_FORMAT_R32G32B32A32_SFLOAT;  // HDR light, as the renderer takes an environment
}  // namespace

std::string EnvironmentMap::create(Device& device, nvvk::ResourceAllocator& alloc, std::span<const glm::vec4> pixels, uint32_t width, uint32_t height) {
  destroy();
  if(width == 0 || height == 0 || pixels.size() != size_t(width) * height)
    return std::format("the environment image is {} pixels for {} x {}", pixels.size(), width, height);
  m_alloc   = &alloc;
  m_device  = device.context().getDevice();
  auto fail = [&](std::string_view what, VkResult result) {
    destroy();
    return std::format("{} ({})", what, string_VkResult(result));
  };

  const VkExtent2D        size{width, height};
  const uint32_t          levels = nvvk::mipLevels(size);
  const VkImageCreateInfo imageInfo{
      .sType       = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .imageType   = VK_IMAGE_TYPE_2D,
      .format      = kFormat,
      .extent      = {width, height, 1},
      .mipLevels   = levels,
      .arrayLayers = 1,
      .samples     = VK_SAMPLE_COUNT_1_BIT,
      .tiling      = VK_IMAGE_TILING_OPTIMAL,
      .usage       = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
  };
  const VkImageViewCreateInfo viewInfo{
      .sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .viewType         = VK_IMAGE_VIEW_TYPE_2D,
      .format           = kFormat,
      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1},
  };
  if(const VkResult r = alloc.createImage(m_image, imageInfo, viewInfo); r != VK_SUCCESS)
    return fail("the environment image doesn't fit in GPU memory", r);

  const VkSamplerCreateInfo samplerInfo{
      .sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
      .magFilter    = VK_FILTER_LINEAR,
      .minFilter    = VK_FILTER_LINEAR,
      .mipmapMode   = VK_SAMPLER_MIPMAP_MODE_LINEAR,
      .addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,  // round the horizon
      .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      .maxLod       = VK_LOD_CLAMP_NONE,
  };
  if(const VkResult r = vkCreateSampler(m_device, &samplerInfo, nullptr, &m_sampler); r != VK_SUCCESS)
    return fail("the environment's sampler could not be made", r);
  m_image.descriptor.sampler = m_sampler;

  // level 0 through staging, then each level blitted from the one above, all left for shaders to read
  nvvk::StagingUploader uploader;
  uploader.init(&alloc, true);
  m_image.descriptor.imageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  VkResult            r          = uploader.appendImage(m_image, pixels, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  const VkCommandPool pool       = nvvk::createTransientCommandPool(m_device, device.queue().familyIndex);
  VkCommandBuffer     cmd        = VK_NULL_HANDLE;
  if(r == VK_SUCCESS)
    r = nvvk::beginSingleTimeCommands(cmd, m_device, pool);
  if(r == VK_SUCCESS) {
    uploader.cmdUploadAppended(cmd);
    nvvk::cmdGenerateMipmaps(cmd, m_image.image, size, levels);
    std::lock_guard lock(device.queueLock());
    r = nvvk::endSingleTimeCommands(cmd, m_device, pool, device.queue().queue);
  }
  vkDestroyCommandPool(m_device, pool, nullptr);
  uploader.deinit();
  if(r != VK_SUCCESS)
    return fail("the environment image could not be copied to the GPU", r);
  return {};
}

void EnvironmentMap::destroy() {
  if(m_alloc)
    m_alloc->destroyImage(m_image);
  if(m_sampler)
    vkDestroySampler(m_device, m_sampler, nullptr);
  m_image   = {};
  m_sampler = VK_NULL_HANDLE;
  m_alloc   = nullptr;
  m_device  = VK_NULL_HANDLE;
}

}  // namespace fv::render
