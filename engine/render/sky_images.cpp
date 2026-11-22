#include "engine/render/sky_images.hpp"

#include <nvvk/barriers.hpp>

#include <volk.h>

#include <algorithm>

namespace fv::render::sky {

VkResult makeImage(nvvk::ResourceAllocator& alloc, nvvk::Image& image, VkExtent3D extent, VkFormat format, uint32_t levels) {
  const bool              volume = extent.depth > 1;
  const VkImageCreateInfo imageInfo{
      .sType       = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .imageType   = volume ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D,
      .format      = format,
      .extent      = extent,
      .mipLevels   = levels,
      .arrayLayers = 1,
      .samples     = VK_SAMPLE_COUNT_1_BIT,
      .tiling      = VK_IMAGE_TILING_OPTIMAL,
      .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
  };
  const VkImageViewCreateInfo viewInfo{
      .sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .viewType         = volume ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D,
      .format           = format,
      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1},
  };
  const VkResult r             = alloc.createImage(image, imageInfo, viewInfo);
  image.descriptor.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
  return r;
}

VkResult makeLevelView(VkDevice device, const nvvk::Image& image, VkFormat format, bool volume, VkImageView& view) {
  const VkImageViewCreateInfo viewInfo{
      .sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .image            = image.image,
      .viewType         = volume ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D,
      .format           = format,
      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
  };
  return vkCreateImageView(device, &viewInfo, nullptr, &view);
}

VkResult makeSampler(VkDevice device, bool repeatU, bool repeatV, VkSampler& sampler) {
  const auto mode = [](bool repeat) {
    return repeat ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  };
  const VkSamplerCreateInfo info{
      .sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
      .magFilter    = VK_FILTER_LINEAR,
      .minFilter    = VK_FILTER_LINEAR,
      .mipmapMode   = VK_SAMPLER_MIPMAP_MODE_LINEAR,
      .addressModeU = mode(repeatU),
      .addressModeV = mode(repeatV),
      .addressModeW = mode(repeatV),
      .maxLod       = VK_LOD_CLAMP_NONE,
  };
  return vkCreateSampler(device, &info, nullptr, &sampler);
}

void generateMips(VkCommandBuffer cmd, VkImage image, VkExtent3D extent, uint32_t levels) {
  const auto at = [&](uint32_t level) {
    return VkOffset3D{int32_t(std::max(extent.width >> level, 1u)), int32_t(std::max(extent.height >> level, 1u)),
                      int32_t(std::max(extent.depth >> level, 1u))};
  };
  for(uint32_t level = 1; level < levels; ++level) {
    // the level above written (by the passes, or the last blit) before it is read
    nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_2_TRANSFER_BIT);
    const VkImageBlit blit{
        .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1},
        .srcOffsets     = {{0, 0, 0}, at(level - 1)},
        .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1},
        .dstOffsets     = {{0, 0, 0}, at(level)},
    };
    vkCmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_GENERAL, image, VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_LINEAR);
  }
}

void clearImage(VkCommandBuffer cmd, VkImage image, const VkClearColorValue& clear) {
  const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
  vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &range);
}

void computeBarrier(VkCommandBuffer cmd) {
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT
                             | VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_UNIFORM_READ_BIT);
}

}  // namespace fv::render::sky
