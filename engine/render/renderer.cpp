#include "engine/render/renderer.hpp"

#include "engine/render/device.hpp"
#include "engine/render/studio.hpp"
#include "engine/scene/surroundings.hpp"
#include "engine/render/shaders/shader_io.h"

#include <glm/gtc/quaternion.hpp>
#include <nvvk/barriers.hpp>
#include <nvvk/commands.hpp>
#include <nvvk/acceleration_structures.hpp>
#include <nvutils/logger.hpp>

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <format>
#include <mutex>

namespace fv::render {

namespace {
// The frame's picture, sRGB-encoded by the develop pass: the swapchain nvvk picks is UNORM, so its blit
// copies what it is given
constexpr VkFormat kOutputFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
// The frame's light: linear and unbounded, at full float precision, as samples are added to its mean
constexpr VkFormat kLightFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
// The surface hits a path may have, the camera's the first: what the old app asked of its renderer
// (rtxMaxBounces), deep enough that a path almost always ends by escaping or by Russian roulette
constexpr uint32_t kMaxBounces = 32;
// The brightest channel indirect light may add to a sample, in scene light before the exposure: the
// old renderer's still clamp at exposure 1 (fv_lighting.cpp, kFireflyClampStill), which it kept for
// any exposure within a factor of 4. Fixed here, so the exposure only develops the light.
constexpr float kFireflyClamp = 64.0f;
// A light sample that would add less than this share of what a pixel holds has its shadow ray traced
// only in proportion (contribution_roulette.h): the old renderer's (ptShadowShare), which bounds the
// noise it adds to that share of the pixel
constexpr float kShadowShare = 0.05f;

// A scene smaller than this (in scene units) has its ground's fade disk made for this size
constexpr float kMinSceneRadius = 1e-3f;
constexpr VkBuildAccelerationStructureFlagsKHR kTlasBuildFlags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;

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

// An image for a pass to write, `extent`'s size, its one view the whole image
VkResult makeImage(nvvk::ResourceAllocator& alloc, nvvk::Image& image, VkFormat format, VkImageUsageFlags usage, VkExtent2D extent) {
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
}  // namespace

std::string Renderer::init(Device& device) {
  m_device           = &device;
  m_alloc            = &device.allocator();
  const VkDevice dev = device.context().getDevice();

  // The environment's image, and the buffer each frame's PathFrame is written into
  const std::vector<glm::vec4> studio = studioImage();
  if(std::string error = m_environment.create(device, *m_alloc, studio, kStudioWidth, kStudioHeight); !error.empty())
    return "The studio environment could not be made: " + error + ".";
  if(const VkResult r = m_alloc->createBuffer(m_frameData, sizeof(shaderio::PathFrame),
                                              VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT
                                                  | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT);
     r != VK_SUCCESS)
    return std::format("The path tracer's frame buffer could not be made ({}).", string_VkResult(r));

  if(std::string error = buildEmptyTlas(device, *m_alloc, m_emptyTlas); !error.empty())
    return error;
  const auto pipelineStarted = std::chrono::steady_clock::now();
  if(std::string error = m_pathTrace.init(dev); !error.empty())
    return error;
  LOGI("Renderer: the path tracer's pipeline made in %.0f ms\n",
       std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - pipelineStarted).count());
  if(std::string error = m_develop.init(dev); !error.empty())
    return error;
  if(std::string error = m_timer.init(device); !error.empty())
    return error;

  m_ready = true;
  return {};
}

void Renderer::deinit() {
  if(!m_device)
    return;
  m_device->waitIdle();
  m_scene.reset();
  m_retired.clear();
  m_sceneWait.reset();
  m_alloc->destroyImage(m_light);
  m_alloc->destroyImage(m_output);
  m_imageExtent = {};
  m_environment.destroy();
  m_alloc->destroyBuffer(m_frameData);
  m_alloc->destroyAcceleration(m_emptyTlas);
  m_pathTrace.deinit();
  m_develop.deinit();
  m_timer.deinit();
  m_alloc  = nullptr;
  m_device = nullptr;
  m_ready  = false;
}

void Renderer::setScene(std::shared_ptr<GpuScene> scene, const scene::Bounds& bounds, const VkSemaphoreSubmitInfo& ready, uint64_t lastFrame) {
  if(m_scene)
    m_retired.push_back({.scene = std::move(m_scene), .lastFrame = lastFrame});
  m_scene       = std::move(scene);
  m_sceneWait   = ready;
  m_sceneBounds = bounds;
  m_samples     = 0;
}

void Renderer::setStage(const scene::Stage& stage) {
  if(stage.view != m_stage.view || stage.surroundings != m_stage.surroundings)
    m_samples = 0;  // the look only develops the light
  m_stage = stage;
}

void Renderer::setShadowRoulette(bool on) {
  if(on != m_shadowRoulette)
    m_samples = 0;  // the two don't mix: each still's time and grain are its own
  m_shadowRoulette = on;
}

void Renderer::setFraming(const scene::Framing& framing) {
  if(framing != m_framing)
    m_samples = 0;  // the view's field follows the frame
  m_framing = framing;
}

void Renderer::releaseRetired(uint64_t completedFrame) {
  std::erase_if(m_retired, [&](const Retired& retired) { return retired.lastFrame <= completedFrame; });
}

VkImage Renderer::record(VkCommandBuffer cmd, VkExtent2D extent) {
  if(extent.width > 0 && extent.height > 0)
    m_viewAspect = float(extent.width) / float(extent.height);
  if(!m_ready || !ensureImages(extent))
    return VK_NULL_HANDLE;

  // the light is kept from frame to frame: the last frame's path tracer and develop must be done with
  // it (a new one has nothing to keep); the picture isn't: its last copy out must be done with it
  if(std::exchange(m_lightFresh, false))
    nvvk::cmdImageMemoryBarrier(cmd, {.image         = m_light.image,
                                      .oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED,
                                      .newLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                      .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                      .dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                      .srcAccessMask = VK_ACCESS_2_NONE,
                                      .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
  else
    nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                           VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                           VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  nvvk::cmdImageMemoryBarrier(cmd, {.image         = m_output.image,
                                    .oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED,
                                    .newLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                    .srcStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_NONE,
                                    .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
  m_timer.poll();
  if(m_samples < kMaxSamples) {
    if(m_samples == 0) {
      m_lightStarted = std::chrono::steady_clock::now();
      m_timer.resetTotal();
    }
    writeFrameData(cmd, extent);
    m_timer.begin(cmd);
    m_pathTrace.record(cmd, {.tlas             = hasScene() ? m_scene->tlas() : m_emptyTlas.accel,
                             .light            = m_light.descriptor.imageView,
                             .environment      = m_environment.descriptor(),
                             .environmentTable = m_environment.tableDescriptor(),
                             .frame            = m_frameData.address,
                             .sample           = m_samples,
                             .extent           = extent});
    m_timer.end(cmd);
    if(++m_samples == kMaxSamples)
      LOGI("Renderer: %u samples of each of %u x %u pixels in %.2f s; the GPU's path tracer %.2f ms a sample\n", kMaxSamples,
           extent.width, extent.height, std::chrono::duration<double>(std::chrono::steady_clock::now() - m_lightStarted).count(),
           m_timer.count() > 0 ? m_timer.totalMs() / m_timer.count() : 0.0);
    nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                           VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  }
  m_develop.record(cmd, {.light     = m_light.descriptor.imageView,
                         .picture   = m_output.descriptor.imageView,
                         .extent    = extent,
                         .look      = m_stage.look,
                         .frameRect = m_framing.rect(m_viewAspect)});
  nvvk::cmdImageMemoryBarrier(cmd, {.image         = m_output.image,
                                    .oldLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                    .newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT});
  return m_output.image;
}

void Renderer::writeFrameData(VkCommandBuffer cmd, VkExtent2D extent) {
  const shaderio::PathFrame frameData = pathFrame(extent);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_READ_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
  vkCmdUpdateBuffer(cmd, m_frameData.buffer, 0, sizeof(frameData), &frameData);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}

bool Renderer::ensureImages(VkExtent2D extent) {
  if(m_output.image && m_imageExtent.width == extent.width && m_imageExtent.height == extent.height)
    return true;
  vkQueueWaitIdle(m_device->queue().queue);  // earlier frames may still read the old ones
  m_alloc->destroyImage(m_light);
  m_alloc->destroyImage(m_output);
  m_imageExtent = {};

  VkResult r = makeImage(*m_alloc, m_light, kLightFormat, VK_IMAGE_USAGE_STORAGE_BIT, extent);
  if(r == VK_SUCCESS)
    r = makeImage(*m_alloc, m_output, kOutputFormat, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, extent);
  if(r != VK_SUCCESS) {
    LOGE("Renderer: the %u x %u light and picture could not be made (%s)\n", extent.width, extent.height, string_VkResult(r));
    m_alloc->destroyImage(m_light);
    m_alloc->destroyImage(m_output);
    return false;
  }
  m_imageExtent = extent;
  m_lightFresh  = true;
  m_samples     = 0;
  return true;
}

shaderio::PathFrame Renderer::pathFrame(VkExtent2D extent) const {
  const scene::RayFrame     ray    = scene::rayFrame(m_stage.view, m_framing, extent.width, extent.height);
  const scene::Environment& env    = m_stage.surroundings.environment;
  const scene::Ground&      ground = m_stage.surroundings.ground;
  const scene::Sun&         sun    = m_stage.surroundings.sun;
  using Background                 = scene::Environment::Background;

  const glm::quat turn     = glm::angleAxis(env.rotationDeg * scene::kDegree, glm::vec3(0.0f, 1.0f, 0.0f));
  const bool      hasImage = env.source == scene::Environment::Source::Studio;
  const glm::vec3 plain    = env.source == scene::Environment::Source::Plain ? env.plainColor : glm::vec3(0.0f);
  const float     blur     = env.background == Background::Blurred && hasImage ?
                                 environmentBlur(env.blur, m_environment.width(), m_environment.height()) :
                                 0.0f;
  // the ground: at the scene's lowest point, fading out over `fade` scene radii about its centre; with
  // no scene, at 0 and endless, as the app's empty stage
  const bool      hasScene  = this->hasScene();
  const bool      hasGround = ground.mode != scene::Ground::Mode::Off;
  const glm::vec3 centre    = hasScene ? m_sceneBounds.center() : glm::vec3(0.0f);
  const float     height    = hasScene ? m_sceneBounds.min.y : 0.0f;
  const float fadeRadius = hasScene && ground.fade > 0.0f ? std::max(m_sceneBounds.radius(), kMinSceneRadius) * ground.fade : 0.0f;
  // the sun's disk as 1 - cos of its half angle, as 2 sin^2 of half that, which keeps a small disk's
  const float halfSin     = std::sin(0.5f * sun.halfAngle());
  const float oneMinusCos = 2.0f * halfSin * halfSin;
  return {
      .eye             = glm::vec4(ray.eye, 1.0f),
      .forward         = glm::vec4(ray.forward, 0.0f),
      .right           = glm::vec4(ray.right, 0.0f),
      .up              = glm::vec4(ray.up, 0.0f),
      .envRotation     = glm::vec4(turn.x, turn.y, turn.z, turn.w),
      .envColor        = glm::vec4(plain, hasImage ? 1.0f : 0.0f),
      .backgroundColor = glm::vec4(env.backgroundColor, env.background == Background::Color ? 1.0f : 0.0f),
      .ground          = glm::vec4(height, centre.x, centre.z, fadeRadius),
      .groundColor     = glm::vec4(ground.color, hasGround ? 1.0f : 0.0f),
      .toSun           = glm::vec4(sun.direction(), oneMinusCos),
      .sunIrradiance   = glm::vec4(sun.intensity * sun.color, sun.on ? 1.0f : 0.0f),
      .parts           = hasScene ? m_scene->partTable() : 0,  // nothing is hit without one
      .materials       = hasScene ? m_scene->materials() : 0,
      .size            = glm::uvec2(extent.width, extent.height),
      .envIntensity    = env.intensity,
      .envBlur         = blur,
      .groundRoughness = ground.roughness,
      .maxBounces      = kMaxBounces,
      .fireflyClamp    = kFireflyClamp,
      .shadowShare     = m_shadowRoulette ? kShadowShare : 0.0f,
  };
}

}  // namespace fv::render
