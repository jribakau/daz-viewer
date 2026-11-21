#include "engine/render/still_denoiser.hpp"

#include "engine/render/device.hpp"
#include "engine/render/images.hpp"
#include "engine/render/shaders/shader_io.h"

#include "still_keep.slang.h"  // the Keep pass's SPIR-V, compiled from Slang at build time

#include <nvutils/logger.hpp>
#include <nvvk/barriers.hpp>

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <format>

namespace fv::render {

namespace {
constexpr uint32_t kGroupSize = 16;  // still_keep.slang's numthreads, in x and y

constexpr uint32_t kDenoisedBinding = 0;
constexpr uint32_t kLightBinding    = 1;
constexpr uint32_t kMomentsBinding  = 2;

static_assert(sizeof(shaderio::StillKeepPush) == 16);

// The samples a pixel between the still's denoises as it refines (the old app's DENOISE_SPP), before
// the schedule's step grows with them (StillSchedule)
constexpr uint32_t kDenoiseInterval = 8;

// The guides' means and the light's moments in full floats, as the old renderer's: averaging 500
// samples into a half float would lose the last ones' share; the depth the nearest, the motion none.
// The output in full floats too: Keep detail writes the still's own light into it, a sun's disk past
// a half float's range.
constexpr VkFormat kGuideFormat   = VK_FORMAT_R32G32B32A32_SFLOAT;
constexpr VkFormat kMomentsFormat = VK_FORMAT_R32_SFLOAT;
constexpr VkFormat kDepthFormat   = VK_FORMAT_R32_SFLOAT;
constexpr VkFormat kMotionFormat  = VK_FORMAT_R16G16_SFLOAT;
constexpr VkFormat kOutputFormat  = VK_FORMAT_R32G32B32A32_SFLOAT;
// What the path tracer writes and the network reads, or the network writes and the develop pass reads
constexpr VkImageUsageFlags kUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
// The output's, which a capture copies too (CaptureReadback)
constexpr VkImageUsageFlags kOutputUsage = kUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

}  // namespace

std::string StillDenoiser::init(Device& device) {
  m_device                                      = &device;
  m_alloc                                       = &device.allocator();
  const VkDescriptorSetLayoutBinding bindings[] = {
      {.binding = kDenoisedBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
      {.binding = kLightBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
      {.binding = kMomentsBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
  };
  if(std::string error = m_keep.init(device.context().getDevice(), "still's Keep detail pass", bindings,
                                     sizeof(shaderio::StillKeepPush), still_keep_slang);
     !error.empty())
    return error;
  return m_timer.init(device);
}

void StillDenoiser::deinit() {
  destroyImages();
  m_keep.deinit();
  m_timer.deinit();
  m_device = nullptr;
  m_alloc  = nullptr;
}

void StillDenoiser::destroyImages() {
  if(!m_alloc)
    return;
  for(nvvk::Image* image : {&m_diffuseAlbedo, &m_specularAlbedo, &m_normalRoughness, &m_moments, &m_depth, &m_motion, &m_output})
    m_alloc->destroyImage(*image);
  m_extent   = {};
  m_denoised = 0;
}

void StillDenoiser::release(RayReconstruction& rr) {
  destroyImages();
  rr.release(RayReconstruction::Network::Still);
}

bool StillDenoiser::madeAt(VkExtent2D extent) const {
  return m_output.image && sameSize(m_extent, extent);
}

uint64_t StillDenoiser::imageBytes(VkExtent2D extent) {
  // ensure()'s: the three guides, the moments, the depth, the output and the motion
  uint64_t bytes = 0;
  for(const VkFormat format : {kGuideFormat, kGuideFormat, kGuideFormat, kMomentsFormat, kDepthFormat, kOutputFormat, kMotionFormat})
    bytes += render::imageBytes(format, extent);
  return bytes;
}

bool StillDenoiser::ensure(VkCommandBuffer cmd, RayReconstruction& rr, VkExtent2D extent) {
  if(sameSize(extent, m_failedAt)) {
    if(m_output.image) {  // it failed here: what it holds is of no use
      vkQueueWaitIdle(m_device->queue().queue);
      release(rr);
    }
    return false;
  }
  if(m_output.image && sameSize(m_extent, extent))
    return true;
  vkQueueWaitIdle(m_device->queue().queue);  // earlier frames may still read the old ones
  release(rr);

  VkResult r = VK_SUCCESS;
  for(auto [image, format] : {std::pair{&m_diffuseAlbedo, kGuideFormat}, std::pair{&m_specularAlbedo, kGuideFormat},
                              std::pair{&m_normalRoughness, kGuideFormat}, std::pair{&m_moments, kMomentsFormat},
                              std::pair{&m_depth, kDepthFormat}, std::pair{&m_output, kOutputFormat}})
    if(r == VK_SUCCESS)
      r = makeImage(*m_alloc, *image, format, image == &m_output ? kOutputUsage : kUsage, extent);
  if(r == VK_SUCCESS)
    r = makeImage(*m_alloc, m_motion, kMotionFormat, kUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT, extent);
  std::string error = r == VK_SUCCESS ? std::string() : std::format("its images could not be made ({})", string_VkResult(r));
  // the network first: nothing recorded refers to the images yet, so a failure can free them
  if(error.empty())
    error = rr.create(RayReconstruction::Network::Still, cmd, extent, extent);
  if(error.empty()) {
    // kept from frame to frame in VK_IMAGE_LAYOUT_GENERAL: what they held is nothing yet; the motion zero
    for(nvvk::Image* image : {&m_diffuseAlbedo, &m_specularAlbedo, &m_normalRoughness, &m_moments, &m_depth, &m_output, &m_motion})
      nvvk::cmdImageMemoryBarrier(cmd, {.image         = image->image,
                                        .oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED,
                                        .newLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                        .srcStageMask  = VK_PIPELINE_STAGE_2_NONE,
                                        .dstStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                        .srcAccessMask = VK_ACCESS_2_NONE,
                                        .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT});
    const VkClearColorValue       zero{};
    const VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cmd, m_motion.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &whole);
    nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           VK_ACCESS_2_MEMORY_WRITE_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
  }
  if(!error.empty()) {
    LOGE("Renderer: the still's denoiser: %s; the still is shown as it is at %u x %u\n", error.c_str(), extent.width,
         extent.height);
    release(rr);
    m_failedAt = extent;
    return false;
  }
  LOGI("Renderer: the still is denoised by DLSS Ray Reconstruction at %u x %u\n", extent.width, extent.height);
  m_extent = extent;
  restart();
  return true;
}

StillDenoiser::Guides StillDenoiser::guides() const {
  return {.diffuseAlbedo   = m_diffuseAlbedo.descriptor.imageView,
          .specularAlbedo  = m_specularAlbedo.descriptor.imageView,
          .normalRoughness = m_normalRoughness.descriptor.imageView,
          .moments         = m_moments.descriptor.imageView,
          .depth           = m_depth.descriptor.imageView};
}

void StillDenoiser::restart() {
  m_schedule.forget();
  m_tried    = 0;
  m_denoised = 0;
  m_count    = 0;
  m_timer.resetTotal();
}

bool StillDenoiser::update(VkCommandBuffer cmd, RayReconstruction& rr, const Still& still) {
  if(!m_output.image || still.guideSamples == 0)
    return true;
  // the look moved Keep detail's threshold: what it kept of the image shown is for another exposure
  const bool thresholdMoved = m_denoised > 0 && still.keepThreshold != m_threshold;
  if(!thresholdMoved) {
    // once an image: the still's last one stays on the frames after it
    if(still.guideSamples == m_tried)
      return true;
    // counted in the guides' samples, to the light's last
    const bool     final      = still.samples >= still.maxSamples;
    const uint32_t guidesLast = still.maxSamples - (still.samples - still.guideSamples);
    if(!m_schedule.isDue(still.guideSamples, kDenoiseInterval, final, kHandoffSamples, guidesLast))
      return true;
  }
  m_tried     = still.guideSamples;
  m_threshold = still.keepThreshold;
  m_schedule.markDenoised(still.guideSamples);  // a failure isn't tried again each frame
  ++m_count;

  // the light and the guides the path tracer wrote, before the network reads them; its output no
  // longer read by the last develop
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
                         VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
  m_timer.begin(cmd);
  const RayReconstruction::Images images{
      .color           = still.light,
      .diffuseAlbedo   = rrImage(m_diffuseAlbedo),
      .specularAlbedo  = rrImage(m_specularAlbedo),
      .normalRoughness = rrImage(m_normalRoughness),
      .motion          = rrImage(m_motion),
      .depth           = rrImage(m_depth),
      .output          = rrImage(m_output),
  };
  // nothing moved, and nothing before it is of this image: no jitter, and no history
  const std::string error = rr.evaluate(RayReconstruction::Network::Still, cmd, images,
                                        {.worldToView = still.worldToView, .viewToClip = still.viewToClip, .reset = true});
  if(error.empty() && still.keepThreshold > 0.0f) {
    nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                           VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                           VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    const VkDescriptorImageInfo outputInfo{.imageView = m_output.descriptor.imageView, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    const VkDescriptorImageInfo lightInfo{.imageView = still.light.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    const VkDescriptorImageInfo momentsInfo{.imageView = m_moments.descriptor.imageView, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    const VkWriteDescriptorSet writes[] = {storageImage(kDenoisedBinding, &outputInfo), storageImage(kLightBinding, &lightInfo),
                                           storageImage(kMomentsBinding, &momentsInfo)};
    const shaderio::StillKeepPush push{.size      = glm::uvec2(m_extent.width, m_extent.height),
                                       .threshold = still.keepThreshold,
                                       .samples   = still.guideSamples};
    m_keep.dispatch(cmd, writes, &push, m_extent, kGroupSize);
  }
  m_timer.end(cmd);
  // the output, before the develop pass reads it
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  if(!error.empty()) {
    LOGE("Renderer: the still's denoiser: %s at %u samples; the still is shown as it is at %u x %u\n", error.c_str(),
         still.samples, m_extent.width, m_extent.height);
    m_failedAt = m_extent;
    m_denoised = 0;
    return false;
  }
  m_denoised = still.samples;
  return true;
}

}  // namespace fv::render
