#pragma once

#include "engine/render/ray_reconstruction.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>
#include <vulkan/utility/vk_format_utils.h>
#include <vulkan/vulkan_core.h>

#include <cstdint>

namespace fv::render {

/// The bytes an image of `format` `extent`'s size holds as its texels pack (makeImage's: one level),
/// before what the GPU's own layout adds
inline uint64_t imageBytes(VkFormat format, VkExtent2D extent) {
  return uint64_t(vkuFormatTexelBlockSize(format)) * extent.width * extent.height;
}

/// Makes an image for a pass to write, `extent`'s size, its one view the whole image
inline VkResult makeImage(nvvk::ResourceAllocator& alloc, nvvk::Image& image, VkFormat format, VkImageUsageFlags usage, VkExtent2D extent) {
  const VkImageCreateInfo imageInfo{
      .sType       = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .imageType   = VK_IMAGE_TYPE_2D,
      .format      = format,
      .extent      = {extent.width, extent.height, 1},
      .mipLevels   = 1,
      .arrayLayers = 1,
      .samples     = VK_SAMPLE_COUNT_1_BIT,
      .tiling      = VK_IMAGE_TILING_OPTIMAL,
      .usage       = usage,
  };
  const VkImageViewCreateInfo viewInfo{
      .sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .viewType         = VK_IMAGE_VIEW_TYPE_2D,
      .format           = format,
      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
  };
  return alloc.createImage(image, imageInfo, viewInfo);
}

/// A pass's write of a storage image, at `binding`
inline VkWriteDescriptorSet storageImage(uint32_t binding, const VkDescriptorImageInfo* info) {
  return {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
          .dstBinding      = binding,
          .descriptorCount = 1,
          .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
          .pImageInfo      = info};
}

/// A pass's write of an image it samples (its info's sampler), at `binding`
inline VkWriteDescriptorSet sampledImage(uint32_t binding, const VkDescriptorImageInfo* info) {
  return {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
          .dstBinding      = binding,
          .descriptorCount = 1,
          .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
          .pImageInfo      = info};
}

/// An image as Ray Reconstruction takes it
inline RayReconstruction::Image rrImage(const nvvk::Image& image) {
  return {.image = image.image, .view = image.descriptor.imageView, .format = image.format};
}

/// Whether two sizes are the same
inline bool sameSize(VkExtent2D a, VkExtent2D b) {
  return a.width == b.width && a.height == b.height;
}

}  // namespace fv::render
