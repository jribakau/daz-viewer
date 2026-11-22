#pragma once

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>
#include <vulkan/vulkan_core.h>

#include <cstdint>

namespace fv::render::sky {

/// An image the sky's passes write as storage and its readers sample, `extent`'s size (a depth past 1 is
/// a volume), with `levels` mip levels, its view all of them; GENERAL for life once made so (the one
/// layout legal for both), which its descriptor says. Its sampler is the caller's.
VkResult makeImage(nvvk::ResourceAllocator& alloc, nvvk::Image& image, VkExtent3D extent, VkFormat format, uint32_t levels = 1);
/// A view of `image`'s first level alone: a storage write takes one level
VkResult makeLevelView(VkDevice device, const nvvk::Image& image, VkFormat format, bool volume, VkImageView& view);
/// A linear sampler that repeats along u and v as asked (a volume's w as v) and clamps otherwise
VkResult makeSampler(VkDevice device, bool repeatU, bool repeatV, VkSampler& sampler);
/// An image's mip chain (a volume's too), each level blitted from the one above, the image GENERAL
/// throughout, which a blit may read and write: no level is moved through UNDEFINED, whose transition an
/// inferred barrier (nvvk's cmdGenerateMipmaps) leaves unordered against the frames still reading it.
/// The caller has had what came before (the frames in flight, the passes that wrote the first level)
/// finish first, as its other compute and transfer work waits for them.
void generateMips(VkCommandBuffer cmd, VkImage image, VkExtent3D extent, uint32_t levels);
/// The image's every level set to `clear` (GENERAL)
void clearImage(VkCommandBuffer cmd, VkImage image, const VkClearColorValue& clear);
/// A compute pass's writes made visible to the compute passes after it
void computeBarrier(VkCommandBuffer cmd);
/// How many groups of `group` cover `size`
inline uint32_t groupsOf(uint32_t size, uint32_t group) {
  return (size + group - 1) / group;
}

}  // namespace fv::render::sky
