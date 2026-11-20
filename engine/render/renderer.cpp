#include "engine/render/renderer.hpp"

#include "engine/render/device.hpp"
#include "engine/scene/lighting.hpp"
#include "engine/render/shaders/first_hit_io.h"
#include "engine/render/test_pattern.hpp"

#include "first_hit.slang.h"  // the pass's SPIR-V, compiled from Slang at build time

#include <glm/gtc/quaternion.hpp>
#include <nvvk/barriers.hpp>
#include <nvvk/commands.hpp>
#include <nvvk/acceleration_structures.hpp>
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
// The flat shading's light while the sun is off
const glm::vec3 kToLight = glm::normalize(glm::vec3(0.4f, 0.8f, 0.45f));

// A scene smaller than this (in scene units) has its ground's fade disk made for this size
constexpr float kMinSceneRadius = 1e-3f;
// The empty stage the camera frames before there is a scene: a standing figure's height and room, metres
constexpr float kEmptyStageHeight    = 1.8f;
constexpr float kEmptyStageHalfWidth = 0.5f;
constexpr VkBuildAccelerationStructureFlagsKHR kTlasBuildFlags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;

// What the camera frames before there is a scene: the room a standing figure takes, on the floor
scene::Bounds emptyStage() {
  scene::Bounds bounds;
  bounds.add(glm::vec3(-kEmptyStageHalfWidth, 0.0f, -kEmptyStageHalfWidth));
  bounds.add(glm::vec3(kEmptyStageHalfWidth, kEmptyStageHeight, kEmptyStageHalfWidth));
  return bounds;
}

// A TLAS with nothing in it, for the frames before a scene: the pass then draws only the
// surroundings. Its instance buffer and scratch are only read by the build, so they go after it.
std::string buildEmptyTlas(Device& device, nvvk::ResourceAllocator& alloc, nvvk::AccelerationStructure& tlas) {
  const VkDevice dev = device.context().getDevice();
  nvvk::Buffer   instances, scratch;
  auto           finish = [&](std::string error) {
    alloc.destroyBuffer(instances);
    alloc.destroyBuffer(scratch);
    if(!error.empty())
      alloc.destroyAcceleration(tlas);
    return error;
  };
  // the build's input must lie somewhere, though it reads none of it
  VkResult r = alloc.createBuffer(instances, sizeof(VkAccelerationStructureInstanceKHR),
                                  VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT
                                      | VK_BUFFER_USAGE_2_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
  nvvk::AccelerationStructureBuildData build{.asType = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR};
  build.addGeometry(build.makeInstanceGeometry(0, instances.address));
  const VkAccelerationStructureBuildSizesInfoKHR sizes = build.finalizeGeometry(dev, kTlasBuildFlags);
  if(r == VK_SUCCESS)
    r = alloc.createAcceleration(tlas, build.makeCreateInfo());

  VkPhysicalDeviceAccelerationStructurePropertiesKHR asProperties{
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
  VkPhysicalDeviceProperties2 properties{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &asProperties};
  vkGetPhysicalDeviceProperties2(device.context().getPhysicalDevice(), &properties);
  const VkDeviceSize alignment = asProperties.minAccelerationStructureScratchOffsetAlignment;
  if(r == VK_SUCCESS)  // an empty build may need no scratch, but a buffer has a size
    r = alloc.createBuffer(scratch, std::max(sizes.buildScratchSize, alignment),
                           VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT,
                           VMA_MEMORY_USAGE_AUTO, {}, alignment);
  if(r != VK_SUCCESS)
    return finish(std::format("The empty scene's TLAS could not be made ({}).", string_VkResult(r)));

  const VkCommandPool pool = nvvk::createTransientCommandPool(dev, device.queue().familyIndex);
  VkCommandBuffer     cmd  = VK_NULL_HANDLE;
  r                        = nvvk::beginSingleTimeCommands(cmd, dev, pool);
  if(r == VK_SUCCESS) {
    build.cmdBuildAccelerationStructure(cmd, tlas.accel, scratch.address);
    std::lock_guard lock(device.queueLock());
    r = nvvk::endSingleTimeCommands(cmd, dev, pool, device.queue().queue);
  }
  vkDestroyCommandPool(dev, pool, nullptr);
  return finish(r == VK_SUCCESS ? std::string() :
                                  std::format("The empty scene's TLAS could not be built ({}).", string_VkResult(r)));
}

static_assert(sizeof(shaderio::GpuPart) == 32);
static_assert(sizeof(shaderio::GpuMaterial) == 32);
static_assert(offsetof(shaderio::FirstHitFrame, parts) == 176);
static_assert(sizeof(shaderio::FirstHitFrame) == 224);
static_assert(sizeof(shaderio::FirstHitPush) == 8);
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

  // The environment's image, and the buffer each frame's FirstHitFrame is written into
  const std::vector<glm::vec4> studio = scene::studioImage();
  if(std::string error = m_environment.create(device, m_alloc, studio, scene::kStudioWidth, scene::kStudioHeight);
     !error.empty())
    return "The studio environment could not be made: " + error + ".";
  if(const VkResult r = m_alloc.createBuffer(m_frameData, sizeof(shaderio::FirstHitFrame),
                                             VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT
                                                 | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT);
     r != VK_SUCCESS)
    return std::format("The first-hit pass's frame buffer could not be made ({}).", string_VkResult(r));

  if(std::string error = buildEmptyTlas(device, m_alloc, m_emptyTlas); !error.empty())
    return error;
  m_sceneBounds = emptyStage();
  frameScene();  // at the first frame, which gives the view's shape

  // The first-hit pass: the TLAS, the output image and the environment, pushed each frame
  const VkDescriptorSetLayoutBinding bindings[] = {
      {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
      {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
      {.binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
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
  m_environment.destroy();
  m_alloc.destroyBuffer(m_frameData);
  m_alloc.destroyAcceleration(m_emptyTlas);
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
  if(m_ready && ensureOutput(extent))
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

shaderio::FirstHitFrame Renderer::firstHitFrame(VkExtent2D extent) const {
  const scene::RayFrame     ray    = m_camera.rayFrame(extent.width, extent.height);
  const scene::Environment& env    = m_lighting.environment;
  const scene::Ground&      ground = m_lighting.ground;
  using Background                 = scene::Environment::Background;

  const glm::quat turn     = glm::angleAxis(env.rotationDeg * scene::kDegree, glm::vec3(0.0f, 1.0f, 0.0f));
  const bool      hasImage = env.source == scene::Environment::Source::Studio;
  const glm::vec3 plain    = env.source == scene::Environment::Source::Plain ? env.plainColor : glm::vec3(0.0f);
  const float     blur     = env.background == Background::Blurred && hasImage ?
                                 scene::environmentBlur(env.blur, m_environment.width(), m_environment.height()) :
                                 0.0f;
  // the ground: at the scene's lowest point, fading out over `fade` scene radii about its centre; with
  // no scene, at 0 and endless, as the app's empty stage
  const bool      hasScene  = this->hasScene();
  const bool      hasGround = ground.mode != scene::Ground::Mode::Off;
  const glm::vec3 centre    = hasScene ? m_sceneBounds.center() : glm::vec3(0.0f);
  const float     height    = hasScene ? m_sceneBounds.min.y : 0.0f;
  const float fadeRadius = hasScene && ground.fade > 0.0f ? std::max(m_sceneBounds.radius(), kMinSceneRadius) * ground.fade : 0.0f;
  return {
      .eye             = glm::vec4(ray.eye, 1.0f),
      .forward         = glm::vec4(ray.forward, 0.0f),
      .right           = glm::vec4(ray.right, 0.0f),
      .up              = glm::vec4(ray.up, 0.0f),
      .frameRect       = m_camera.lens().frameRect(m_viewAspect),
      .toSun           = glm::vec4(m_lighting.sun.on ? m_lighting.sun.direction() : kToLight, 0.0f),
      .envRotation     = glm::vec4(turn.x, turn.y, turn.z, turn.w),
      .envColor        = glm::vec4(plain, hasImage ? 1.0f : 0.0f),
      .backgroundColor = glm::vec4(env.backgroundColor, env.background == Background::Color ? 1.0f : 0.0f),
      .ground          = glm::vec4(height, centre.x, centre.z, fadeRadius),
      .groundColor     = glm::vec4(ground.color, hasGround ? 1.0f : 0.0f),
      .parts           = hasScene ? m_scene->partTable() : 0,  // nothing is hit without one
      .materials       = hasScene ? m_scene->materials() : 0,
      .size            = glm::uvec2(extent.width, extent.height),
      .exposure        = m_look.exposure * kAcesExposureScale,
      .envIntensity    = env.intensity,
      .envBlur         = blur,
      .pad0            = 0.0f,
      .pad1            = 0.0f,
      .pad2            = 0.0f,
  };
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
  const VkAccelerationStructureKHR                   tlas = hasScene() ? m_scene->tlas() : m_emptyTlas.accel;
  const VkWriteDescriptorSetAccelerationStructureKHR tlasWrite{
      .sType                      = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
      .accelerationStructureCount = 1,
      .pAccelerationStructures    = &tlas,
  };
  const VkDescriptorImageInfo outputInfo{.imageView = m_output.descriptor.imageView, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkDescriptorImageInfo environmentInfo = m_environment.descriptor();
  const VkWriteDescriptorSet  writes[]        = {
      {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .pNext = &tlasWrite, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR},
      {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
       .dstBinding      = 1,
       .descriptorCount = 1,
       .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
       .pImageInfo      = &outputInfo},
      {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
       .dstBinding      = 2,
       .descriptorCount = 1,
       .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
       .pImageInfo      = &environmentInfo},
  };
  vkCmdPushDescriptorSet(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipelineLayout, 0, uint32_t(std::size(writes)), writes);

  // this frame's data: the last frame's dispatch must be done reading it, and this one waits for it
  const shaderio::FirstHitFrame frameData = firstHitFrame(extent);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_READ_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
  vkCmdUpdateBuffer(cmd, m_frameData.buffer, 0, sizeof(frameData), &frameData);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  const shaderio::FirstHitPush push{.frame = m_frameData.address};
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
