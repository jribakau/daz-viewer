#include "engine/render/renderer.hpp"

#include "engine/render/device.hpp"
#include "engine/render/jitter.hpp"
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

// How long after the view last changed Ray Reconstruction goes on drawing it: a drag's pauses stay
// with it, and its history settles, before the still takes over
constexpr auto kDlssHold = std::chrono::milliseconds(150);
// The still's samples over which the picture blends from Ray Reconstruction's last frame into the
// accumulation (a smoothstep): it is as clean as the network's by about then
constexpr uint32_t kHandoffSamples = 128;
// The depth guide's planes, in scene units (metres) along the view: nearer than a lens comes, and past
// any studio's far wall
constexpr float kDepthNear = 0.01f;
constexpr float kDepthFar  = 10000.0f;
// Ray Reconstruction's images (the old renderer's formats): the sample in half floats, which the
// sample's cap keeps it under; the diffuse albedo in bytes; the rest in half floats, the depth in full
constexpr VkFormat kRrColorFormat           = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat kRrDiffuseAlbedoFormat   = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat kRrSpecularAlbedoFormat  = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat kRrNormalRoughnessFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat kRrMotionFormat          = VK_FORMAT_R16G16_SFLOAT;
constexpr VkFormat kRrDepthFormat           = VK_FORMAT_R32_SFLOAT;
constexpr VkFormat kRrOutputFormat          = VK_FORMAT_R16G16B16A16_SFLOAT;
// What the path tracer writes and the network reads, or the network writes and the develop pass reads
constexpr VkImageUsageFlags kRrUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

// The view as Ray Reconstruction takes it: from the world to the camera's space, x right, y up,
// looking down -z
glm::mat4 worldToViewOf(const scene::RayFrame& ray) {
  const glm::vec3 x = glm::normalize(ray.right), y = glm::normalize(ray.up), z = -ray.forward;
  glm::mat4       m(1.0f);
  for(int i = 0; i < 3; ++i) {
    m[i][0] = x[i];
    m[i][1] = y[i];
    m[i][2] = z[i];
  }
  m[3] = glm::vec4(-glm::dot(x, ray.eye), -glm::dot(y, ray.eye), -glm::dot(z, ray.eye), 1.0f);
  return m;
}

// The camera's space to Vulkan's clip space (y down, as the image's rows run): the ray frame's field,
// and the depth guide's z / w, 0 at kDepthNear and 1 at kDepthFar (path_trace.slang's depthOf)
glm::mat4 viewToClipOf(const scene::RayFrame& ray) {
  glm::mat4 m(0.0f);
  m[0][0] = 1.0f / glm::length(ray.right);
  m[1][1] = -1.0f / glm::length(ray.up);
  m[2][2] = kDepthFar / (kDepthNear - kDepthFar);
  m[2][3] = -1.0f;
  m[3][2] = kDepthNear * kDepthFar / (kDepthNear - kDepthFar);
  return m;
}

// How much of the picture is the still's light, `samples` into it after Ray Reconstruction
bool sameSize(VkExtent2D a, VkExtent2D b) {
  return a.width == b.width && a.height == b.height;
}

float handoffShare(uint32_t samples) {
  const float t = std::min(float(samples) / float(kHandoffSamples), 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

RayReconstruction::Image rrImage(const nvvk::Image& image, VkFormat format) {
  return {.image = image.image, .view = image.descriptor.imageView, .format = format};
}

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

Renderer::Renderer() = default;

Renderer::~Renderer() {
  deinit();
}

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
  if(std::string error = m_pathTrace.init(dev, PathTracePass::Variant::Accumulate); !error.empty())
    return error;
  LOGI("Renderer: the path tracer's pipeline made in %.0f ms\n",
       std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - pipelineStarted).count());
  if(std::string error = m_develop.init(dev); !error.empty())
    return error;
  if(std::string error = m_timer.init(device); !error.empty())
    return error;
  if(std::string error = m_dlssTimer.init(device); !error.empty())
    return error;

  // NGX takes 1.5 s to start: the first frames don't wait for it (startedRayReconstruction). It records
  // nothing and submits nothing, so it shares the device with them.
  m_rrStarting =
      std::async(std::launch::async,
                 [this, instance = device.context().getInstance(), gpu = device.context().getPhysicalDevice(), dev]() -> std::string {
                   if(std::string why = m_rr.init(instance, gpu, dev); !why.empty())
                     return why;
                   return m_pathTraceDlss.init(dev, PathTracePass::Variant::DlssFrame);
                 });

  m_lastChange = std::chrono::steady_clock::now();
  m_ready      = true;
  return {};
}

void Renderer::deinit() {
  if(!m_device)
    return;
  if(m_rrStarting.valid())
    m_rrStarting.wait();
  m_rrStarting = {};
  m_rrStarted  = false;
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
  destroyRayReconstructionImages();
  m_rr.deinit();
  m_pathTraceDlss.deinit();
  m_develop.deinit();
  m_timer.deinit();
  m_dlssTimer.deinit();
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
  lightChanged(true);
}

void Renderer::setStage(const scene::Stage& stage) {
  // the look only develops the light; a view moved is motion the network follows
  if(stage.surroundings != m_stage.surroundings)
    lightChanged(true);
  else if(stage.view != m_stage.view)
    lightChanged(false);
  m_stage = stage;
}

void Renderer::lightChanged(bool appearance) {
  m_samples    = 0;
  m_lastChange = std::chrono::steady_clock::now();
  if(appearance)
    m_rrReset = true;
}

void Renderer::setShadowRoulette(bool on) {
  if(on != m_shadowRoulette)
    m_samples = 0;  // the two don't mix: each still's time and grain are its own
  m_shadowRoulette = on;
}

void Renderer::setRayReconstruction(bool on) {
  if(on == m_rrOn)
    return;
  m_rrOn       = on;
  m_rrReset    = true;  // on again: its history is of frames long gone
  m_rrFailedAt = {};    // and what failed is tried again
  // off: its memory back (nothing of it exists before NGX has started, whose thread owns m_rr until then)
  if(!on && m_rrStarted) {
    vkQueueWaitIdle(m_device->queue().queue);  // earlier frames may still read them
    destroyRayReconstructionImages();          // the still then shows its own light only
    m_rr.release();
  }
}

void Renderer::setFraming(const scene::Framing& framing) {
  if(framing != m_framing)
    lightChanged(false);  // the view's field follows the frame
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
  m_dlssTimer.poll();
  // the network while the view changes and a moment after, then the still
  float      lightShare = 1.0f;
  const bool moving     = std::chrono::steady_clock::now() - m_lastChange < kDlssHold;
  const bool rrStarted  = startedRayReconstruction();  // asked each frame, so the log says when it is
  if(moving && m_rrOn && rrStarted && !sameSize(extent, m_rrFailedAt) && ensureRayReconstruction(cmd, extent)
     && recordDlssFrame(cmd)) {
    lightShare = 0.0f;
  } else {
    m_lastFrameDlss = false;
    recordSample(cmd, extent);
    if(m_handoff) {
      lightShare = handoffShare(m_samples);
      m_handoff  = lightShare < 1.0f;
    }
  }
  const VkImageView denoised = m_rrImages.output.image ? m_rrImages.output.descriptor.imageView : m_light.descriptor.imageView;
  m_develop.record(cmd, {.light      = m_light.descriptor.imageView,
                         .picture    = m_output.descriptor.imageView,
                         .denoised   = denoised,
                         .lightShare = lightShare,
                         .extent     = extent,
                         .look       = m_stage.look,
                         .frameRect  = m_framing.rect(m_viewAspect)});
  nvvk::cmdImageMemoryBarrier(cmd, {.image         = m_output.image,
                                    .oldLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                    .newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT});
  return m_output.image;
}

void Renderer::recordSample(VkCommandBuffer cmd, VkExtent2D extent) {
  if(m_samples < kMaxSamples) {
    if(m_samples == 0) {
      m_lightStarted = std::chrono::steady_clock::now();
      m_timer.resetTotal();
    }
    writeFrameData(cmd, pathFrame(extent, glm::vec2(0.0f)));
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
}

bool Renderer::startedRayReconstruction() {
  if(m_rrStarted || !m_rrStarting.valid() || m_rrStarting.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    return m_rrStarted;
  const std::string why = m_rrStarting.get();
  m_rrStarted           = why.empty();
  if(m_rrStarted)
    LOGI("Renderer: DLSS Ray Reconstruction draws the view while it moves\n");
  else if(m_rr.available())  // NGX started, and the DLSS frame's pipeline didn't
    LOGE("Renderer: %s DLSS Ray Reconstruction is off.\n", why.c_str());
  else
    LOGW("Renderer: DLSS Ray Reconstruction isn't available (%s): the view is path traced without it\n", why.c_str());
  return m_rrStarted;
}

bool Renderer::ensureRayReconstruction(VkCommandBuffer cmd, VkExtent2D extent) {
  if(m_rrImages.output.image && sameSize(m_rr.createdOutput(), extent))
    return true;
  const VkExtent2D in = m_rr.inputSize(extent);
  if(in.width == 0 || in.height == 0)
    return false;                            // a view too small for it: path traced
  vkQueueWaitIdle(m_device->queue().queue);  // earlier frames may still read the old ones
  destroyRayReconstructionImages();

  VkResult r = makeImage(*m_alloc, m_rrImages.color, kRrColorFormat, kRrUsage, in);
  if(r == VK_SUCCESS)
    r = makeImage(*m_alloc, m_rrImages.diffuseAlbedo, kRrDiffuseAlbedoFormat, kRrUsage, in);
  if(r == VK_SUCCESS)
    r = makeImage(*m_alloc, m_rrImages.specularAlbedo, kRrSpecularAlbedoFormat, kRrUsage, in);
  if(r == VK_SUCCESS)
    r = makeImage(*m_alloc, m_rrImages.normalRoughness, kRrNormalRoughnessFormat, kRrUsage, in);
  if(r == VK_SUCCESS)
    r = makeImage(*m_alloc, m_rrImages.motion, kRrMotionFormat, kRrUsage, in);
  if(r == VK_SUCCESS)
    r = makeImage(*m_alloc, m_rrImages.depth, kRrDepthFormat, kRrUsage, in);
  if(r == VK_SUCCESS)
    r = makeImage(*m_alloc, m_rrImages.output, kRrOutputFormat, kRrUsage, extent);
  std::string error = r == VK_SUCCESS ? m_rr.create(cmd, in, extent) :
                                        std::format("its images could not be made ({})", string_VkResult(r));
  if(!error.empty()) {
    LOGE("Renderer: DLSS Ray Reconstruction: %s; the view is path traced without it at %u x %u\n", error.c_str(),
         extent.width, extent.height);
    destroyRayReconstructionImages();
    m_rrFailedAt = extent;
    return false;
  }
  LOGI("Renderer: DLSS Ray Reconstruction from %u x %u to %u x %u\n", in.width, in.height, extent.width, extent.height);
  m_rrReset = true;
  return true;
}

void Renderer::destroyRayReconstructionImages() {
  if(!m_alloc)
    return;
  for(nvvk::Image* image : {&m_rrImages.color, &m_rrImages.diffuseAlbedo, &m_rrImages.specularAlbedo,
                            &m_rrImages.normalRoughness, &m_rrImages.motion, &m_rrImages.depth, &m_rrImages.output})
    m_alloc->destroyImage(*image);
  m_handoff       = false;
  m_lastFrameDlss = false;
}

bool Renderer::recordDlssFrame(VkCommandBuffer cmd) {
  const VkExtent2D in     = m_rr.createdInput();
  const glm::vec2  jitter = dlssJitter(m_dlssFrames + 1);  // never the pixel's corner, which frame 0 would be

  // the sample and its guides are written whole, once the network has read the last ones; the output
  // too, once the last develop has read it
  for(nvvk::Image* image : {&m_rrImages.color, &m_rrImages.diffuseAlbedo, &m_rrImages.specularAlbedo,
                            &m_rrImages.normalRoughness, &m_rrImages.motion, &m_rrImages.depth})
    nvvk::cmdImageMemoryBarrier(cmd, {.image         = image->image,
                                      .oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED,
                                      .newLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                      .srcStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                      .dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                      .srcAccessMask = VK_ACCESS_2_NONE,
                                      .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
  nvvk::cmdImageMemoryBarrier(cmd, {.image         = m_rrImages.output.image,
                                    .oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED,
                                    .newLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                    .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                    .srcAccessMask = VK_ACCESS_2_NONE,
                                    .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});

  // the camera now, and in the last DLSS frame, which the motion is from: none after a gap, when the
  // network starts over anyway
  const scene::RayFrame  ray      = scene::rayFrame(m_stage.view, m_framing, in.width, in.height);
  const scene::RayFrame& previous = m_lastFrameDlss ? m_lastDlssRay : ray;
  shaderio::PathFrame    frame    = pathFrame(in, jitter);
  frame.prevEye                   = glm::vec4(previous.eye, 1.0f);
  frame.prevForward               = glm::vec4(previous.forward, 0.0f);
  frame.prevRight                 = glm::vec4(previous.right, 0.0f);
  frame.prevUp                    = glm::vec4(previous.up, 0.0f);
  writeFrameData(cmd, frame);

  m_dlssTimer.begin(cmd);
  m_pathTraceDlss.record(cmd, {.tlas             = hasScene() ? m_scene->tlas() : m_emptyTlas.accel,
                               .light            = m_rrImages.color.descriptor.imageView,
                               .environment      = m_environment.descriptor(),
                               .environmentTable = m_environment.tableDescriptor(),
                               .frame            = m_frameData.address,
                               .sample           = m_dlssFrames,
                               .extent           = in,
                               .diffuseAlbedo    = m_rrImages.diffuseAlbedo.descriptor.imageView,
                               .specularAlbedo   = m_rrImages.specularAlbedo.descriptor.imageView,
                               .normalRoughness  = m_rrImages.normalRoughness.descriptor.imageView,
                               .motion           = m_rrImages.motion.descriptor.imageView,
                               .depth            = m_rrImages.depth.descriptor.imageView});
  m_dlssTimer.end(cmd);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);

  // a drawn frame the network didn't see may have moved anything: it starts over (the old renderer's rule)
  const RayReconstruction::Images images{
      .color           = rrImage(m_rrImages.color, kRrColorFormat),
      .diffuseAlbedo   = rrImage(m_rrImages.diffuseAlbedo, kRrDiffuseAlbedoFormat),
      .specularAlbedo  = rrImage(m_rrImages.specularAlbedo, kRrSpecularAlbedoFormat),
      .normalRoughness = rrImage(m_rrImages.normalRoughness, kRrNormalRoughnessFormat),
      .motion          = rrImage(m_rrImages.motion, kRrMotionFormat),
      .depth           = rrImage(m_rrImages.depth, kRrDepthFormat),
      .output          = rrImage(m_rrImages.output, kRrOutputFormat),
  };
  if(std::string error = m_rr.evaluate(
         cmd, images,
         {.jitter = jitter, .worldToView = worldToViewOf(ray), .viewToClip = viewToClipOf(ray), .reset = m_rrReset || !m_lastFrameDlss});
     !error.empty()) {
    // the output holds nothing this frame: neither it nor the handoff from it is shown
    m_rrFailedAt = m_rr.createdOutput();
    LOGE("Renderer: DLSS Ray Reconstruction: %s; the view is path traced without it at %u x %u\n", error.c_str(),
         m_rrFailedAt.width, m_rrFailedAt.height);
    m_lastFrameDlss = false;
    m_handoff       = false;
    return false;
  }
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);

  m_rrReset       = false;
  m_lastFrameDlss = true;
  m_lastDlssRay   = ray;
  m_handoff       = true;
  m_samples       = 0;  // the still starts when the network stops
  ++m_dlssFrames;
  return true;
}

void Renderer::writeFrameData(VkCommandBuffer cmd, const shaderio::PathFrame& frameData) {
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
  lightChanged(false);
  m_handoff = false;  // the network's last frame is another size
  return true;
}

shaderio::PathFrame Renderer::pathFrame(VkExtent2D extent, glm::vec2 jitter) const {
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
      .prevEye         = glm::vec4(ray.eye, 1.0f),  // no motion, unless a DLSS frame says otherwise
      .prevForward     = glm::vec4(ray.forward, 0.0f),
      .prevRight       = glm::vec4(ray.right, 0.0f),
      .prevUp          = glm::vec4(ray.up, 0.0f),
      .parts           = hasScene ? m_scene->partTable() : 0,  // nothing is hit without one
      .materials       = hasScene ? m_scene->materials() : 0,
      .size            = glm::uvec2(extent.width, extent.height),
      .envIntensity    = env.intensity,
      .envBlur         = blur,
      .groundRoughness = ground.roughness,
      .maxBounces      = kMaxBounces,
      .fireflyClamp    = kFireflyClamp,
      .shadowShare     = m_shadowRoulette ? kShadowShare : 0.0f,
      .jitter          = jitter,
      .depthNear       = kDepthNear,
      .depthFar        = kDepthFar,
  };
}

}  // namespace fv::render
