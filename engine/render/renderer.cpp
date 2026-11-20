#include "engine/render/renderer.hpp"

#include "engine/render/device.hpp"
#include "engine/render/shaders/first_hit_io.h"
#include "engine/render/test_pattern.hpp"

#include "first_hit.slang.h"  // the pass's SPIR-V, compiled from Slang at build time

#include <nvvk/barriers.hpp>
#include <nvvk/check_error.hpp>
#include <nvvk/swapchain.hpp>
#include <nvutils/logger.hpp>

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <format>
#include <mutex>

namespace fv::render {

namespace {
// The pass's picture, sRGB-encoded by the shader: the swapchain nvvk picks is UNORM, so its blit copies
// what it is given
constexpr VkFormat kOutputFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
// ACES takes the exposure over 0.6, as the app's tmExposure (fv_lighting.cpp) gives it the renderer:
// three.js's ACES divides by 0.6 first, and the app's exposures date from when three drew them
constexpr float    kAcesExposureScale = 1.0f / 0.6f;
constexpr uint32_t kGroupSize         = 16;  // first_hit.slang's numthreads
const glm::vec3    kToLight           = glm::normalize(glm::vec3(0.4f, 0.8f, 0.45f));

static_assert(sizeof(shaderio::GpuPart) == 32);
static_assert(sizeof(shaderio::GpuMaterial) == 32);
static_assert(offsetof(shaderio::FirstHitPush, parts) == 96);
static_assert(sizeof(shaderio::FirstHitPush) == 128);  // Vulkan's least maxPushConstantsSize
}  // namespace

std::string Renderer::init(Device& device) {
  m_device           = &device;
  const VkDevice dev = device.context().getDevice();

  const VmaAllocatorCreateInfo vmaInfo{
      .flags            = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT,
      .physicalDevice   = device.context().getPhysicalDevice(),
      .device           = dev,
      .instance         = device.context().getInstance(),
      .vulkanApiVersion = VK_API_VERSION_1_4,
  };
  if(const VkResult r = m_alloc.init(vmaInfo); r != VK_SUCCESS)
    return std::format("The GPU memory allocator could not be set up ({}).", string_VkResult(r));

  // The first-hit pass: the TLAS and the output image, pushed each frame
  const VkDescriptorSetLayoutBinding bindings[] = {
      {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
      {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
  };
  const VkDescriptorSetLayoutCreateInfo setInfo{
      .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
      .flags        = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT,
      .bindingCount = uint32_t(std::size(bindings)),
      .pBindings    = bindings,
  };
  NVVK_CHECK(vkCreateDescriptorSetLayout(dev, &setInfo, nullptr, &m_setLayout));
  const VkPushConstantRange pushRange{.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT, .offset = 0, .size = sizeof(shaderio::FirstHitPush)};
  const VkPipelineLayoutCreateInfo layoutInfo{
      .sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
      .setLayoutCount         = 1,
      .pSetLayouts            = &m_setLayout,
      .pushConstantRangeCount = 1,
      .pPushConstantRanges    = &pushRange,
  };
  NVVK_CHECK(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &m_pipelineLayout));

  const VkShaderModuleCreateInfo moduleInfo{
      .sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .codeSize = sizeof(first_hit_slang),
      .pCode    = reinterpret_cast<const uint32_t*>(first_hit_slang),
  };
  const VkComputePipelineCreateInfo pipelineInfo{
      .sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
      .stage  = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                 .pNext = &moduleInfo,
                 .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                 .pName = "main"},
      .layout = m_pipelineLayout,
  };
  if(const VkResult r = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &m_pipeline); r != VK_SUCCESS)
    return std::format("The first-hit pass's pipeline could not be made ({}).", string_VkResult(r));

  m_ready = true;
  return {};
}

void Renderer::deinit() {
  if(!m_device)
    return;
  const VkDevice dev = m_device->context().getDevice();
  {
    std::lock_guard lock(m_device->queueLock());
    vkDeviceWaitIdle(dev);
  }
  m_scene.reset();
  m_retired.clear();
  m_sceneWait.reset();
  m_alloc.destroyImage(m_output);
  m_outputExtent = {};
  vkDestroyPipeline(dev, m_pipeline, nullptr);
  vkDestroyPipelineLayout(dev, m_pipelineLayout, nullptr);
  vkDestroyDescriptorSetLayout(dev, m_setLayout, nullptr);
  m_pipeline       = VK_NULL_HANDLE;
  m_pipelineLayout = VK_NULL_HANDLE;
  m_setLayout      = VK_NULL_HANDLE;
  m_alloc.deinit();
  m_device = nullptr;
  m_ready  = false;
}

void Renderer::setScene(std::shared_ptr<GpuScene> scene, const scene::Bounds& bounds, const VkSemaphoreSubmitInfo& ready, uint64_t lastFrame) {
  if(m_scene)
    m_retired.push_back({.scene = std::move(m_scene), .lastFrame = lastFrame});
  m_scene       = std::move(scene);
  m_sceneWait   = ready;
  m_sceneBounds = bounds;
  if(!std::exchange(m_keepNextView, false))
    frameScene();
}

void Renderer::releaseRetired(uint64_t completedFrame) {
  std::erase_if(m_retired, [&](const Retired& retired) { return retired.lastFrame <= completedFrame; });
}

void Renderer::frameScene() {
  m_keepNextView = false;  // framed on purpose: a view set before no longer holds the next scene
  if(m_viewAspect > 0.0f)
    m_camera.fit(m_sceneBounds, m_viewAspect);
  else
    m_fitPending = true;  // no frame has given the view's shape yet: the first one fits it
}

void Renderer::setView(const scene::CameraView& view) {
  m_camera.lookAt(view.eye, view.target);
  scene::Lens lens   = m_camera.lens();
  lens.focalLengthMm = view.focalLengthMm;
  m_camera.setLens(lens);
  m_keepNextView = true;
  m_fitPending   = false;
}

void Renderer::setFrameAspect(float aspect) {
  scene::Lens lens = m_camera.lens();
  lens.frameAspect = aspect;
  m_camera.setLens(lens);
}

void Renderer::record(VkCommandBuffer cmd, nvvk::Swapchain& swapchain, VkExtent2D extent, double timeSeconds) {
  if(extent.width > 0 && extent.height > 0) {
    m_viewAspect = float(extent.width) / float(extent.height);
    if(std::exchange(m_fitPending, false))
      m_camera.fit(m_sceneBounds, m_viewAspect);
  }
  if(m_ready && hasScene() && ensureOutput(extent))
    recordFirstHit(cmd, swapchain, extent);
  else
    recordTestPattern(cmd, swapchain, extent, timeSeconds);
}

bool Renderer::ensureOutput(VkExtent2D extent) {
  if(m_output.image && m_outputExtent.width == extent.width && m_outputExtent.height == extent.height)
    return true;
  vkQueueWaitIdle(m_device->queue().queue);  // earlier frames may still read the old one
  m_alloc.destroyImage(m_output);
  m_outputExtent = {};

  const VkImageCreateInfo imageInfo{
      .sType       = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .imageType   = VK_IMAGE_TYPE_2D,
      .format      = kOutputFormat,
      .extent      = {extent.width, extent.height, 1},
      .mipLevels   = 1,
      .arrayLayers = 1,
      .samples     = VK_SAMPLE_COUNT_1_BIT,
      .tiling      = VK_IMAGE_TILING_OPTIMAL,
      .usage       = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
  };
  const VkImageViewCreateInfo viewInfo{
      .sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
      .viewType         = VK_IMAGE_VIEW_TYPE_2D,
      .format           = kOutputFormat,
      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
  };
  if(const VkResult r = m_alloc.createImage(m_output, imageInfo, viewInfo); r != VK_SUCCESS) {
    LOGE("Renderer: the %u x %u output image could not be made (%s)\n", extent.width, extent.height, string_VkResult(r));
    return false;
  }
  m_outputExtent = extent;
  return true;
}

void Renderer::recordFirstHit(VkCommandBuffer cmd, nvvk::Swapchain& swapchain, VkExtent2D extent) {
  // last frame's blit may still read the image: wait for it, and drop its contents
  nvvk::cmdImageMemoryBarrier(cmd, {.image         = m_output.image,
                                    .oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED,
                                    .newLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                    .srcStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_NONE,
                                    .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});

  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline);
  const VkAccelerationStructureKHR                   tlas = m_scene->tlas();
  const VkWriteDescriptorSetAccelerationStructureKHR tlasWrite{
      .sType                      = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
      .accelerationStructureCount = 1,
      .pAccelerationStructures    = &tlas,
  };
  const VkDescriptorImageInfo outputInfo{.imageView = m_output.descriptor.imageView, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkWriteDescriptorSet writes[] = {
      {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .pNext = &tlasWrite, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR},
      {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
       .dstBinding      = 1,
       .descriptorCount = 1,
       .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
       .pImageInfo      = &outputInfo},
  };
  vkCmdPushDescriptorSet(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipelineLayout, 0, uint32_t(std::size(writes)), writes);

  const scene::RayFrame        frame = m_camera.rayFrame(extent.width, extent.height);
  const shaderio::FirstHitPush push{
      .eye       = glm::vec4(frame.eye, 1.0f),
      .forward   = glm::vec4(frame.forward, 0.0f),
      .right     = glm::vec4(frame.right, 0.0f),
      .up        = glm::vec4(frame.up, 0.0f),
      .toLight   = glm::vec4(kToLight, 0.0f),
      .frameRect = m_camera.lens().frameRect(m_viewAspect),
      .parts     = m_scene->partTable(),
      .materials = m_scene->materials(),
      .size      = glm::uvec2(extent.width, extent.height),
      .exposure  = m_look.exposure * kAcesExposureScale,
      .pad       = 0.0f,
  };
  vkCmdPushConstants(cmd, m_pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  vkCmdDispatch(cmd, (extent.width + kGroupSize - 1) / kGroupSize, (extent.height + kGroupSize - 1) / kGroupSize, 1);

  nvvk::cmdImageMemoryBarrier(cmd, {.image         = m_output.image,
                                    .oldLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                    .newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT});
  swapchain.cmdTransitionImageForOverwrite(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  const VkImageBlit region{
      .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
      .srcOffsets     = {{0, 0, 0}, {int32_t(extent.width), int32_t(extent.height), 1}},
      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
      .dstOffsets     = {{0, 0, 0}, {int32_t(extent.width), int32_t(extent.height), 1}},
  };
  vkCmdBlitImage(cmd, m_output.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, swapchain.getImage(),
                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_NEAREST);
  swapchain.cmdTransitionImageForPresent(cmd);
}

void Renderer::recordTestPattern(VkCommandBuffer cmd, nvvk::Swapchain& swapchain, VkExtent2D extent, double timeSeconds) {
  swapchain.cmdTransitionImageForOverwrite(cmd, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL);
  const VkRenderingAttachmentInfo color{
      .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
      .imageView   = swapchain.getImageView(),
      .imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
      .loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR,
      .storeOp     = VK_ATTACHMENT_STORE_OP_STORE,
      .clearValue  = {.color = {{kTestPatternBackground[0], kTestPatternBackground[1], kTestPatternBackground[2],
                                 kTestPatternBackground[3]}}},
  };
  const VkRenderingInfo renderingInfo{
      .sType                = VK_STRUCTURE_TYPE_RENDERING_INFO,
      .renderArea           = {{0, 0}, extent},
      .layerCount           = 1,
      .colorAttachmentCount = 1,
      .pColorAttachments    = &color,
  };
  vkCmdBeginRendering(cmd, &renderingInfo);
  for(const PatternRect& rect : testPattern(extent.width, extent.height, timeSeconds)) {
    const VkClearAttachment attachment{
        .aspectMask      = VK_IMAGE_ASPECT_COLOR_BIT,
        .colorAttachment = 0,
        .clearValue      = {.color = {{rect.color[0], rect.color[1], rect.color[2], rect.color[3]}}},
    };
    const VkClearRect clearRect{.rect = {{rect.x, rect.y}, {rect.width, rect.height}}, .baseArrayLayer = 0, .layerCount = 1};
    vkCmdClearAttachments(cmd, 1, &attachment, 1, &clearRect);
  }
  vkCmdEndRendering(cmd);
  swapchain.cmdTransitionImageForPresent(cmd);
}

}  // namespace fv::render
