#include "engine/render/hdr_pass.hpp"

#include "engine/render/device.hpp"
#include "engine/render/images.hpp"
#include "engine/render/shaders/hdr_output.h"
#include "engine/render/shaders/shader_io.h"

#include "hdr_compose.slang.h"  // the pass's SPIR-V, compiled from Slang at build time

#include <nvutils/logger.hpp>
#include <nvvk/barriers.hpp>
#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

namespace fv::render {

namespace {
constexpr uint32_t kGroupSize = 16;  // hdr_compose.slang's numthreads, in x and y

constexpr uint32_t kPictureBinding = 0;
constexpr uint32_t kKeptBinding    = 1;
constexpr uint32_t kHdrBinding     = 2;

// The HDR picture, the signal after it, and the SDR picture's copy: half floats, as the picture is
constexpr VkFormat kHdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;

static_assert(sizeof(shaderio::HdrComposePush) == 16);
static_assert(HdrPass::kBytesPerPixel == 2 * 8);  // two RGBA16F images
}  // namespace

std::string HdrPass::init(Device& device) {
  m_device                                      = &device;
  const VkDescriptorSetLayoutBinding bindings[] = {
      {.binding = kPictureBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
      {.binding = kKeptBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
      {.binding = kHdrBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
  };
  return m_pipeline.init(device.context().getDevice(), "HDR output", bindings, sizeof(shaderio::HdrComposePush), hdr_compose_slang);
}

void HdrPass::deinit() {
  if(!m_device)
    return;
  release();
  m_pipeline.deinit();
  m_device = nullptr;
}

bool HdrPass::ensure(VkExtent2D extent) {
  if(made() && sameSize(extent, m_extent))
    return true;
  release();
  nvvk::ResourceAllocator& alloc = m_device->allocator();
  VkResult r = makeImage(alloc, m_hdr, kHdrFormat, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, extent);
  if(r == VK_SUCCESS)
    r = makeImage(alloc, m_kept, kHdrFormat, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, extent);
  if(r != VK_SUCCESS) {
    LOGE("HDR output: its %u x %u images could not be made (%s)\n", extent.width, extent.height, string_VkResult(r));
    release();
    return false;
  }
  m_extent = extent;
  return true;
}

void HdrPass::release() {
  if(!m_device)
    return;
  m_device->allocator().destroyImage(m_hdr);
  m_device->allocator().destroyImage(m_kept);
  m_extent = {};
}

void HdrPass::begin(VkCommandBuffer cmd) {
  // written whole by the develop pass, once the last frame's present has copied it out
  nvvk::cmdImageMemoryBarrier(cmd, {.image         = m_hdr.image,
                                    .oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED,
                                    .newLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                    .srcStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_NONE,
                                    .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
}

void HdrPass::keep(VkCommandBuffer cmd, VkImage picture, VkExtent2D extent) {
  // the last frame's compose is done reading the copy
  nvvk::cmdImageMemoryBarrier(cmd, {.image         = m_kept.image,
                                    .oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED,
                                    .newLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                    .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_NONE,
                                    .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT});
  const VkImageSubresourceLayers layers{.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1};
  const VkImageCopy copy{.srcSubresource = layers, .dstSubresource = layers, .extent = {extent.width, extent.height, 1}};
  vkCmdCopyImage(cmd, picture, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_kept.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  nvvk::cmdImageMemoryBarrier(cmd, {.image         = m_kept.image,
                                    .oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                    .newLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                    .srcStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT});
}

VkImage HdrPass::compose(VkCommandBuffer cmd, VkImage picture, VkImageView pictureView, VkExtent2D extent, const HdrOutput& out) {
  // the overlays' writes (a compute pass, the gizmo's render pass) seen by the compose
  nvvk::cmdImageMemoryBarrier(cmd, {.image        = picture,
                                    .oldLayout    = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    .newLayout    = VK_IMAGE_LAYOUT_GENERAL,
                                    .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                    .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT});
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  const VkDescriptorImageInfo pictureInfo{.imageView = pictureView, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkDescriptorImageInfo keptInfo{.imageView = m_kept.descriptor.imageView, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkDescriptorImageInfo hdrInfo{.imageView = m_hdr.descriptor.imageView, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkWriteDescriptorSet  writes[] = {storageImage(kPictureBinding, &pictureInfo),
                                          storageImage(kKeptBinding, &keptInfo), storageImage(kHdrBinding, &hdrInfo)};
  const bool                  pq       = out.signal == RenderSettings::HdrSignal::Hdr10;
  const shaderio::HdrComposePush push{
      .size       = glm::uvec2(extent.width, extent.height),
      .signal     = pq ? shaderio::kHdrPq : shaderio::kHdrScRgb,
      .paperWhite = pq ? out.levels.whiteNits : out.levels.whiteNits / shaderio::kScRgbNits,
  };
  m_pipeline.dispatch(cmd, writes, &push, extent, kGroupSize);
  nvvk::cmdImageMemoryBarrier(cmd, {.image         = m_hdr.image,
                                    .oldLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                    .newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT});
  return m_hdr.image;
}

}  // namespace fv::render
