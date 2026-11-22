#include "engine/render/renderer.hpp"

#include "engine/render/device.hpp"
#include "engine/render/images.hpp"
#include "engine/render/jitter.hpp"
#include "engine/render/picture.hpp"
#include "engine/render/studio.hpp"
#include "engine/scene/surroundings.hpp"
#include "engine/render/shaders/shader_io.h"
#include "engine/render/shaders/still_keep.h"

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
#include <numeric>

namespace fv::render {

namespace {
// The frame's picture, sRGB-encoded by the develop pass: the swapchain nvvk picks is UNORM, so its blit
// copies what it is given
constexpr VkFormat kOutputFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
// The frame's light: linear and unbounded, at full float precision, as samples are added to its mean;
// the path tracer writes it, the still's denoiser reads it, and a capture copies it (CaptureReadback)
constexpr VkFormat kLightFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
constexpr VkImageUsageFlags kLightUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
// The brightest channel indirect light may add to a DLSS frame's sample, in scene light before the
// exposure (the still's is a setting, RenderSettings::bounceClamp): the old renderer's moving clamp,
// four times its still's. One sample can't average an outlier away, and the network smears what it
// is given into a blotch that crawls.
constexpr float kFireflyClampMoving = RenderSettings::kClampTight;
// A light sample that would add less than this share of what a pixel holds has its shadow ray traced
// only in proportion (contribution_roulette.h): the old renderer's (ptShadowShare), which bounds the
// noise it adds to that share of the pixel
constexpr float kShadowShare = 0.05f;

// How long after the view last changed Ray Reconstruction goes on drawing it: a drag's pauses stay
// with it, and its history settles, before the still takes over
constexpr auto kDlssHold = std::chrono::milliseconds(150);
// A DLSS frame's far cut-out cells, with Steady far leaves on, in pixels of its input across where a
// ray meets the cut-out (cutout_cell.h; the old renderer's ptCutoutCell): a cell's one texel holds
// while the jitter moves the ray in its pixel. Wider, a leaf card's edges coarsen.
constexpr float kCutoutCellPixels = 1.0f;
// The still's samples over which the picture blends from Ray Reconstruction's last frame into the
// accumulation (a smoothstep): it is as clean as the network's by about then
constexpr uint32_t kHandoffSamples = 128;
// The samples a still keeps back while its denoiser is starting (NGX takes 1.5 s from launch), so that
// one done sooner, as a light scene opened with the app is, is denoised all the same: its guides begin
// with them, the denoiser's hand-off's worth, at whose doublings it is first denoised. A still of fewer
// than twice these keeps half of its own.
constexpr uint32_t kSamplesForStartingDenoiser = StillDenoiser::kHandoffSamples;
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

// What ensureRayReconstruction makes of images for a picture `output`'s size from `input`, bytes
uint64_t rayReconstructionImageBytes(VkExtent2D input, VkExtent2D output) {
  uint64_t bytes = imageBytes(kRrOutputFormat, output);
  for(const VkFormat format : {kRrColorFormat, kRrDiffuseAlbedoFormat, kRrSpecularAlbedoFormat,
                               kRrNormalRoughnessFormat, kRrMotionFormat, kRrDepthFormat})
    bytes += imageBytes(format, input);
  return bytes;
}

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

// How much of the picture is the still's, `samples` into it after Ray Reconstruction's moving frames,
// in a hand-off of `end` samples
float handoffShare(uint32_t samples, uint32_t end) {
  const float t = std::min(float(samples) / float(end), 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

// A scene smaller than this (in scene units) has its ground's fade disk made for this size
constexpr float kMinSceneRadius = 1e-3f;
// The least exposure Display › Wire's lines are brightened against: an exposure of 0 shows them black,
// as it shows the picture
constexpr float kLeastWireExposure = 1e-6f;
// Strand hair settling (its small step, shaderio::kSettleStep): how long it settles for, seconds of
// its own time, by which its damping has brought a 60 cm strand held out level to rest
// (strand_settle_test). Its steps a frame are SettlePace's.
constexpr double kSettleSeconds = 4.0;
// The gap a first frame is taken to have, seconds: the steps a live settle's first frame takes (SettlePace)
constexpr double kLiveFirstGap = 1.0 / 60.0;
// How long after a scene that settles its hair anew is drawn its settle starts, unless another comes
// first: a drag's edits come faster (a dial's, a bone's, a figure moved), and each would settle its hair
// again, the next edit's build waiting for the GPU behind a second of the settle's frames (7TEST's two
// hairs take 60 ms of GPU a frame for 15 frames). Its hair is drawn as styled meanwhile, as it is while
// it settles.
constexpr auto kSettleAfter = std::chrono::milliseconds(300);
// A settle's time, added up a frame's steps at a time, has run its kSettleSeconds within this many
// seconds: its rounding, far below a step's
constexpr double kSettleEndSlack = 1e-9;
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
  if(std::string error = m_develop.init(device); !error.empty())
    return error;
  if(std::string error = m_strandSettle.init(device); !error.empty())
    return error;
  if(std::string error = m_timer.init(device); !error.empty())
    return error;
  if(std::string error = m_dlssTimer.init(device); !error.empty())
    return error;
  if(std::string error = m_selection.init(device); !error.empty())
    return error;
  if(std::string error = m_gizmo.init(device); !error.empty())
    return error;
  if(std::string error = m_profiler.init(device); !error.empty())
    return error;
  if(std::string error = m_hdr.init(device); !error.empty())
    return error;
  if(std::string error = m_sky.init(device); !error.empty())
    return error;
  if(std::string error = m_rain.init(device); !error.empty())
    return error;
  if(std::string error = m_weatherBuffer.init(*m_alloc); !error.empty())
    return error;
  m_pixelTimeSums.init(*m_alloc);

  // NGX takes 1.5 s to start: the first frames don't wait for it (startedRayReconstruction). It records
  // nothing and submits nothing, so it shares the device with them; so do the pipelines only its
  // networks' frames use, made beside it. The still denoiser's are apart, so that one failing leaves
  // the moving view's network be, and it doesn't wait for them.
  m_rrStarting    = std::async(std::launch::async, [this, &device, dev]() -> std::string {
    if(std::string why = m_rr.init(device.context().getInstance(), device.context().getPhysicalDevice(), dev); !why.empty())
      return why;
    return m_pathTraceDlss.init(dev, PathTracePass::Variant::DlssFrame);
  });
  m_stillStarting = std::async(std::launch::async, [this, &device, dev]() -> std::string {
    if(std::string error = m_pathTraceStill.init(dev, PathTracePass::Variant::StillGuides); !error.empty())
      return error;
    return m_still.init(device);
  });

  m_lastChange = std::chrono::steady_clock::now();
  m_ready      = true;
  return {};
}

void Renderer::deinit() {
  if(!m_device)
    return;
  for(std::future<std::string>* starting : {&m_rrStarting, &m_stillStarting, &m_timeStarting})
    if(starting->valid())
      starting->wait();
  m_rrStarting    = {};
  m_stillStarting = {};
  m_timeStarting  = {};
  m_rrStarted     = false;
  m_stillStarted  = false;
  m_timeStarted   = false;
  m_timeFailed    = false;
  m_device->waitIdle();
  m_selection.deinit();  // and the scenes its picks hold
  m_gizmo.deinit();
  m_scene.reset();
  m_retired.clear();
  m_retiring.clear();
  m_compaction.reset();
  m_sceneWait.reset();
  m_alloc->destroyImage(m_light);
  m_alloc->destroyImage(m_output);
  m_imageExtent = {};
  m_environment.destroy();
  m_image.reset();
  m_alloc->destroyBuffer(m_frameData);
  m_alloc->destroyAcceleration(m_emptyTlas);
  m_pathTrace.deinit();
  destroyRayReconstructionImages();
  m_still.release(m_rr);
  m_still.deinit();
  m_rr.deinit();
  m_pathTraceDlss.deinit();
  m_pathTraceStill.deinit();
  m_pathTraceTime.deinit();
  m_pixelTimeSums.deinit();
  m_hdr.deinit();
  m_sky.deinit();
  m_rain.deinit();
  m_weatherBuffer.deinit();
  m_develop.deinit();
  m_strandSettle.deinit();
  m_timer.deinit();
  m_dlssTimer.deinit();
  m_profiler.deinit();
  m_alloc  = nullptr;
  m_device = nullptr;
  m_ready  = false;
}

void Renderer::setScene(std::shared_ptr<GpuScene> scene, const scene::Bounds& bounds, const VkSemaphoreSubmitInfo& ready, uint64_t lastFrame) {
  const GpuScene::Change change = scene ? scene->change() : GpuScene::Change{};
  if(scene && m_scene)
    scene->takeSettleScratch(*m_scene);  // a settle still under way goes on in it
  if(m_scene)
    m_retired.push_back({.held = std::move(m_scene), .lastFrame = lastFrame});
  m_scene       = std::move(scene);
  m_sceneWait   = ready;
  m_sceneBounds = bounds;
  m_holding     = false;
  // its strand hair is the last scene's and nothing it collides with moved: as far as it settled, still
  // settling if it was. Otherwise it is drawn as styled from its first frame (put back so, where the last
  // scene's settled: putBackHair), and settles from there once the edits pause, if it settles at all.
  if(!change.settleKept) {
    m_settledSeconds = 0.0;
    m_settleOn       = m_settings.settleHair;
    m_settleDone     = !m_settleOn || !m_scene || !m_scene->settles();
    m_settleStarted  = std::chrono::steady_clock::now();
    m_settleAsked    = m_settleStarted;
    m_compaction.reset();  // what was to be compacted settles anew first
    if(m_scene && m_scene->settles()) {
      m_scene->setSettled(m_settleDone);
      if(m_settleDone)
        m_compaction.arm();  // drawn as styled: the settle's scratch goes once it is drawn
    }
  }
  // the picture changed (nearly always): the still starts over and the network's history goes; a
  // polish draws the same, traced faster, and the still goes on; a planet's ground streamed in another cut
  // under the same scene starts the still over, and the network follows it as it does a light moved
  if(!change.samePicture)
    lightChanged(!change.groundStreamed);
  else
    m_selection.viewChanged();  // each pixel's prop traced against the new TLAS, the same
}

void Renderer::submitted(uint64_t signal) {
  m_selection.submitted(signal);
  m_sky.submitted(signal);
  m_pixelTimeSums.submitted(signal);
  for(std::shared_ptr<void>& held : m_retiring)
    m_retired.push_back({.held = std::move(held), .lastFrame = signal});
  m_retiring.clear();
  m_compaction.submitted(signal);
}

void Renderer::retireReplaced() {
  if(m_scene)
    if(std::shared_ptr<void> replaced = m_scene->takeReplaced())
      m_retiring.push_back(std::move(replaced));
}

void Renderer::dropScene(uint64_t lastFrame, bool holdPicture) {
  if(m_scene)
    m_retired.push_back({.held = std::move(m_scene), .lastFrame = lastFrame});
  m_scene.reset();
  m_holding    = holdPicture;
  m_settleDone = true;  // nothing settles without a scene: the next scene's starts anew
  m_compaction.reset();
  if(!holdPicture)
    lightChanged(true);  // the empty stage, traced anew
}

void Renderer::setStage(const scene::Stage& stage) {
  // the look only develops the light; a view moved is motion the network follows, and light changed
  // it follows as it would a light moving: a drag of the sun or the environment would otherwise start
  // it over every frame (the old renderer's: lighting restarted the still, not the network)
  if(stage.surroundings != m_stage.surroundings)
    m_skyLight = scene::skyLightOf(stage.surroundings);  // what the physical sky lights with (renderer_sky.cpp)
  if(stage.surroundings != m_stage.surroundings || stage.view != m_stage.view || !(stage.backdrop == m_stage.backdrop))
    lightChanged(false);  // (a planet's sea and bodies are the backdrop's)
  // but a mode whose rays take the exposure (Wire's lines, a check's background) traces it again, as the
  // light moving would
  else if(tracesExposure(displayDrawn())
          && (stage.look.exposure != m_stage.look.exposure || stage.look.toneMap != m_stage.look.toneMap))
    lightChanged(false);
  m_stage = stage;
}

std::string Renderer::setEnvironmentImage(const EnvironmentSampling& sampling, uint32_t width, uint32_t height, uint64_t lastFrame) {
  const auto started = std::chrono::steady_clock::now();
  auto       image   = std::make_shared<EnvironmentMap>();
  if(std::string error = image->create(*m_device, *m_alloc, sampling, width, height); !error.empty())
    return error;
  LOGI("Renderer: a %u x %u environment image went up in %.0f ms\n", width, height,
       std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
  if(m_image)
    m_retired.push_back({.held = std::move(m_image), .lastFrame = lastFrame});
  m_image = std::move(image);
  if(m_stage.surroundings.environment.source == scene::Environment::Source::Image)
    lightChanged(false);  // as the light moving would be
  return {};
}

const EnvironmentMap& Renderer::environmentMap() const {
  return m_stage.surroundings.environment.source == scene::Environment::Source::Image && m_image ? *m_image : m_environment;
}

void Renderer::lightChanged(bool appearance) {
  m_samples    = 0;
  m_band       = 0;
  m_lastChange = std::chrono::steady_clock::now();
  m_selection.viewChanged();  // what each pixel shows may have changed with it
  if(appearance)
    m_rrReset = true;
}

void Renderer::setSettings(const RenderSettings& wanted) {
  const RenderSettings settings = wanted.sanitized();
  const RenderSettings was      = std::exchange(m_settings, settings);
  // the samples so far are of other rules: each still's time and grain are its own. A cap moved goes
  // on from them, or ends the still where it is.
  if(RenderSettings::restartsStill(was, settings)) {
    m_samples = 0;
    m_band    = 0;
  }

  if(settings.rayReconstruction != was.rayReconstruction) {
    m_rrReset    = true;  // on again: its history is of frames long gone
    m_rrFailedAt = {};    // and what failed is tried again
    if(!settings.rayReconstruction)
      releaseMovingNetwork();  // its memory back: the still then shows its own light only
  } else if(settings.rayReconstruction && RenderSettings::remakesMovingNetwork(was, settings)) {
    m_rrFailedAt = {};
    releaseMovingNetwork();  // made again in its new mode the next moving frame, with no history
  }

  if(settings.stillDenoiser != was.stillDenoiser) {
    m_still.retry();    // what failed is tried again (on), and the next still is (off)
    m_handoff = false;  // its blend was the other's: the picture is the still's as it now is
    if(settings.stillDenoiser && m_samples >= settings.stillSamples) {
      m_samples = 0;  // a finished still adds no samples its guides could begin with: it starts over
      m_band    = 0;
    }
    // off: its memory back, as Ray Reconstruction's (and nothing of it before it has started)
    if(!settings.stillDenoiser && m_stillStarted) {
      vkQueueWaitIdle(m_device->queue().queue);  // earlier frames may still read them
      m_still.release(m_rr);
      m_stillGuided = false;
    }
  }
}

void Renderer::releaseMovingNetwork() {
  if(!m_rrStarted)
    return;  // nothing of it exists before NGX has started, whose thread owns m_rr until then
  vkQueueWaitIdle(m_device->queue().queue);  // earlier frames may still read them
  destroyRayReconstructionImages();
  m_rr.release(RayReconstruction::Network::Moving);
}

void Renderer::setStillOnly(bool stillOnly) {
  if(stillOnly == m_stillOnly)
    return;
  m_stillOnly = stillOnly;
  lightChanged(false);
  if(stillOnly)
    releaseMovingNetwork();  // its memory for the picture's; made again at the next move of the view
}

void Renderer::setUnwatched(bool unwatched) {
  m_unwatched = unwatched;
}


uint64_t Renderer::pictureBytes(VkExtent2D extent, const RenderSettings& settings, bool rains) {
  // ensureImages', the develop pass's bloom, the still denoiser's once a still begins, the HDR display's
  // pictures where frames may be sent in HDR (made at the picture's size, the window showing it scaled), and
  // the rain's where it rains

  uint64_t bytes = imageBytes(kLightFormat, extent) + imageBytes(kOutputFormat, extent) + BloomPass::imageBytes(extent);
  if(rains)
    bytes += RainPass::imageBytes(extent);
  if(settings.stillDenoiser)
    bytes += StillDenoiser::imageBytes(extent);
  if(settings.hdrDisplay)
    bytes += uint64_t(HdrPass::kBytesPerPixel) * extent.width * extent.height;
  return bytes;
}

void Renderer::setFraming(const scene::Framing& framing) {
  if(framing != m_framing)
    lightChanged(false);  // the view's field follows the frame
  m_framing = framing;
}

void Renderer::releaseRetired(uint64_t completedFrame) {
  m_compaction.completed(completedFrame);
  std::erase_if(m_retired, [&](const Retired& retired) { return retired.lastFrame <= completedFrame; });
  // what the physical sky's clouds leave of its light, as a settled bake measured it: the exposure follows
  if(const std::optional<scene::CloudReading> reading = m_sky.takeReading(completedFrame)) {
    m_cloudReading = *reading;
    m_redevelop    = true;
  }
  m_selection.poll(completedFrame);
  // Display › Time's frames' sums, once they hold the whole picture (each band of a large one): the next
  // frames' colours are against their average, every band's against the same
  if(std::optional<PixelTimeReading> reading = m_pixelTimeSums.poll(completedFrame))
    if(std::optional<PixelTimeReading> whole = m_pixelTimeSweep.add(*reading, m_bands)) {
      if(whole->scale() > 0.0f)
        m_pixelTimeScale = whole->scale();
      m_pixelTimeReading = std::move(whole);
    }
}

void Renderer::recordSelection(VkCommandBuffer cmd) {
  if(!m_ready || !m_output.image)
    return;
  const auto                timed = m_profiler.scope(cmd, FrameProfiler::Section::Selection);
  const shaderio::PathFrame frame = pathFrame(m_imageExtent, glm::vec2(0.0f));  // the ground where it draws it
  const scene::RayFrame     ray   = scene::rayFrame(m_stage.view, m_framing, m_imageExtent.width, m_imageExtent.height);
  m_selection.record(cmd, {.scene       = hasScene() ? m_scene : nullptr,
                           .ray         = ray,
                           .extent      = m_imageExtent,
                           .picture     = m_output.image,
                           .pictureView = m_output.descriptor.imageView,
                           .ground      = frame.groundColor.w > 0.0f ? std::optional(frame.ground) : std::nullopt,
                           .held        = m_holding});
  // the gizmo is the view's, not the scene's: drawn over a picture held as over one traced
  m_gizmo.record(cmd,
                 {.ray = ray, .extent = m_imageExtent, .picture = m_output.image, .pictureView = m_output.descriptor.imageView});
}

uint64_t Renderer::imagesToCome(VkExtent2D extent) const {
  if(!m_ready || extent.width == 0 || extent.height == 0)
    return 0;
  // neither network comes without NGX: started, or starting still
  const bool ngx   = m_rrStarted || m_rrStarting.valid();
  uint64_t   bytes = 0;
  // the moving view's, at its first frame: from the picture's own size, the most NGX denoises up from
  // (asking it the mode's each frame would cost a call into it); none at a size it failed at, nor while
  // a picture of a size of its own is drawn (setStillOnly)
  if(ngx && m_settings.rayReconstruction && !m_stillOnly && !sameSize(extent, m_rrFailedAt)
     && !(m_rrImages.output.image && sameSize(m_rr.createdOutput(RayReconstruction::Network::Moving), extent)))
    bytes += rayReconstructionImageBytes(extent, extent);
  // the still's denoiser's, as a still begins
  if(ngx && m_settings.stillDenoiser && (m_stillStarted || m_stillStarting.valid()) && !(m_stillStarted && m_still.madeAt(extent)))
    bytes += StillDenoiser::imageBytes(extent);
  // the HDR display's pictures, once frames are HDR
  if(m_hdrOutput && !(m_hdr.made() && sameSize(extent, m_imageExtent)))
    bytes += uint64_t(HdrPass::kBytesPerPixel) * extent.width * extent.height;
  return bytes;
}

bool Renderer::settled() const {
  // a settled hair's compaction waits on a frame too; a picture of a size of its own is refined and kept,
  // whatever the view's settings, and a pick waits for the view to come back (recordSelection isn't
  // recorded meanwhile)
  if((m_settings.keepDrawing && !m_stillOnly) || !m_ready || !m_retired.empty() || (!m_stillOnly && !m_selection.idle())
     || m_compaction.pending() || m_redevelop || (m_skyDrawn && m_sky.owes())
     || (m_rain.falling() && showsLight(displayDrawn())))
    return false;  // (the rain's drops fall: each frame draws them anew, where the picture shows light)
  if(m_holding)
    return true;  // the picture held is traced no further: only a setter (its look) changes it
  // Display › Time's pipeline made: a frame starts its still
  if(m_timeStarting.valid() && m_timeStarting.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    return false;
  if((m_samples < maxSamples() && !waiting()) || m_handoff || !m_settleDone)
    return false;
  if(m_stillGuided && m_still.denoisedSamples() < m_samples)
    return false;  // its last denoise is still to come
  return m_stillOnly || std::chrono::steady_clock::now() - m_lastChange >= kDlssHold;
}

void Renderer::idled() {
  m_lastFrameBegan        = {};
  const auto     count    = [this](Untraced why) { return m_untraced[size_t(why)]; };
  const uint32_t untraced = std::accumulate(m_untraced.begin(), m_untraced.end(), 0u);
  if(untraced > 0)
    LOGI(
        "Renderer: %u frames before the picture rested traced nothing: %u for its denoise to come, %u handing off, %u "
        "holding the view, %u for the rest\n",
        untraced, count(Untraced::Denoise), count(Untraced::Handoff), count(Untraced::Holding), count(Untraced::Rest));
  m_untraced = {};
}

bool Renderer::waiting() const {
  if(m_stillGuided || !stillDenoiserStarting())
    return false;
  // started on its thread since the last frame, where a frame takes it up
  const auto ready = [](const std::future<std::string>& starting) {
    return starting.valid() && starting.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
  };
  if(takesUpDenoiserStart(m_rrStarted, ready(m_rrStarting), ready(m_stillStarting)))
    return false;
  const uint32_t cap = maxSamples();
  const uint32_t end = stillEndFor(cap, true, kSamplesForStartingDenoiser);
  return end < cap && m_samples >= end;
}

VkImage Renderer::record(VkCommandBuffer cmd, VkExtent2D extent) {
  if(extent.width > 0 && extent.height > 0)
    m_viewAspect = float(extent.width) / float(extent.height);
  // the gap since the last frame, which the still's samples a frame are paced by
  const auto began = std::chrono::steady_clock::now();
  const bool paced = m_lastFrameBegan != std::chrono::steady_clock::time_point{};
  m_frameGap       = kLiveFirstGap;
  if(paced) {
    const double gapMs = std::chrono::duration<double, std::milli>(began - m_lastFrameBegan).count();
    m_pace.frameBegan(gapMs);
    m_frameGap = gapMs / 1000.0;
  }
  // a planet's water in a wind: its waves travel, and the view stays a moving one (the old renderer's: the
  // still refines once the wind is 0)
  if(WorldFrame::moves(m_stage.backdrop, hasScene() ? m_scene->world().get() : nullptr) && !m_stillOnly) {
    if(paced)
      m_worldFrame.advance(std::chrono::duration<double>(began - m_lastFrameBegan).count());
    lightChanged(false);
  }
  m_lastFrameBegan = began;
  if(m_settings.keepDrawing && !m_stillOnly)
    lightChanged(false);  // as though the view moved this frame: the moving view's frames, to time them
  m_hdrMade = false;
  if(!m_ready || !ensureImages(extent))
    return VK_NULL_HANDLE;
  startedPixelTime();  // asked each frame, so the log says when it is
  const DisplayMode mode = displayDrawn();
  if(!showsLight(mode))
    m_handoff = false;  // display values blend from nothing of the moving view's

  // the light is kept from frame to frame: the last frame's path tracer and develop must be done with
  // it (a new one has nothing to keep); the picture isn't: its last copy out must be done with it
  if(std::exchange(m_lightFresh, false)) {
    m_holding = false;  // a picture held is gone at this size: the stage is drawn empty until the next scene
    nvvk::cmdImageMemoryBarrier(cmd, {.image         = m_light.image,
                                      .oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED,
                                      .newLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                      .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                      .dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                      .srcAccessMask = VK_ACCESS_2_NONE,
                                      .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
  } else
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
  if(m_stillStarted)
    m_still.poll();
  m_profiler.poll();
  // here, before anything this frame records into its timers: a timer read back after its slot is recorded
  // again, before that is submitted, reads what the slot held before (the put back's and the settle's both
  // time their ribbons and builds)
  m_strandSettle.poll();
  recordSky(cmd, began);
  m_redevelop = false;  // developed below with what was read back
  // a scene's TLAS is built the first frame it is drawn, before anything reads it: over BLASes built on the
  // build thread, and its settling hair's as the frames before left it (or as put back here first)
  if(hasScene() && m_scene->settles())
    putBackHair(cmd);
  if(hasScene() && !m_scene->tlasBuilt())
    m_scene->recordTlasBuild(cmd);
  if(hasScene() && m_scene->settles()) {
    if(!m_settleDone || m_settings.settleHair != m_settleOn) {
      const auto timed = m_profiler.scope(cmd, FrameProfiler::Section::Settle);
      recordSettle(cmd);
    } else if(m_settleLog)
      recordSettle(cmd);  // done: it records no more, but reads its timers until the log can say what it took
    // settled in a frame now done: its BLASes compacted, its scratch let go (the picture as it was); tried
    // again the next frame while the sizes it asked for aren't in
    if(m_compaction.due() && m_settleDone && m_scene->compactSettled(cmd))
      m_compaction.done();
    retireReplaced();
  }
  // the weather: the rain's shelter map over the TLAS as the frame draws it, and what the path tracer reads of it
  recordWeather(cmd, extent, began);
  // the network while the view changes and a moment after, then the still
  float      lightShare = 1.0f;
  bool       sameView   = false;  // the frame goes on with the still the frames before drew
  const bool moving     = !m_stillOnly && std::chrono::steady_clock::now() - m_lastChange < kDlssHold;
  const bool rrStarted  = startedRayReconstruction();  // asked each frame, so the log says when it is
  // the moving view and the denoisers take light alone: display values are path traced as they are
  const bool light = showsLight(mode);
  if(m_holding) {
    lightShare = m_lastLightShare;  // the scene is gone: what the last picture was developed from, again
  } else if(moving && light && m_settings.rayReconstruction && rrStarted && !sameSize(extent, m_rrFailedAt)
            && ensureRayReconstruction(cmd, extent) && recordDlssFrame(cmd)) {
    lightShare = 0.0f;
  } else {
    m_lastFrameDlss = false;
    prepareStill(cmd, extent, light && m_settings.stillDenoiser && rrStarted && startedStillDenoiser(), moving);
    const uint32_t before = m_samples, bandBefore = m_band;
    sameView = before > 0 || bandBefore > 0;
    if(m_samples < maxSamples()) {
      const auto timed = m_profiler.scope(cmd, FrameProfiler::Section::StillSamples);
      recordSample(cmd, extent);
    }
    // a frame that traced nothing (not a band of a large picture's sample either), and what drew it: for
    // the log once the viewport rests (idled)
    if(m_samples == before && m_band == bandBefore) {
      const Untraced why = m_stillGuided && m_still.denoisedSamples() < m_samples ? Untraced::Denoise :
                           m_handoff                                              ? Untraced::Handoff :
                           moving                                                 ? Untraced::Holding :
                                                                                    Untraced::Rest;
      ++m_untraced[size_t(why)];
    }
    if(m_stillGuided) {
      const auto timed = m_profiler.scope(cmd, FrameProfiler::Section::StillDenoise);
      if(!m_still.update(cmd, m_rr, stillOf(extent)))
        m_stillGuided = false;  // said in the log; the still is shown as it is
    }
    if(m_handoff) {
      // into the denoised still from its first denoise, the moving view's last frame until then; or
      // into the still as it is, more slowly; over no more samples than the still takes for now, so a
      // short still's blend ends as it does
      const uint32_t end = stillEndFor(maxSamples(), !m_stillGuided && stillDenoiserStarting(), kSamplesForStartingDenoiser);
      lightShare = !m_stillGuided ? handoffShare(m_samples, handoffEndFor(kHandoffSamples, end)) :
                   m_still.denoisedSamples() > 0 ? handoffShare(m_samples, handoffEndFor(StillDenoiser::kHandoffSamples, end)) :
                                                   0.0f;
      m_handoff = lightShare < 1.0f;
    }
  }
  m_lastLightShare = lightShare;
  m_displayNote    = noteOf(moving);
  const VkImageView denoised = m_rrImages.output.image ? m_rrImages.output.descriptor.imageView : m_light.descriptor.imageView;
  VkImageView still = m_stillGuided && m_still.denoisedSamples() > 0 ? m_still.output() : m_light.descriptor.imageView;
  // the rain's drops over the light, before it is developed: the light the develop pass takes, whole
  const VkImageView rained = m_holding ? VK_NULL_HANDLE : composeRain(cmd, still, denoised, lightShare, sameView);
  if(rained) {
    still      = rained;
    lightShare = 1.0f;
  }
  // the picture for an HDR display too, where frames are HDR and its images can be made
  m_hdrMade = m_hdrOutput && m_hdr.ensure(extent);
  if(m_hdrMade)
    m_hdr.begin(cmd);
  const auto          timed = m_profiler.scope(cmd, FrameProfiler::Section::Develop);
  DevelopPass::Inputs develop{.light         = still,
                              .picture       = m_output.descriptor.imageView,
                              .denoised      = denoised,
                              .lightShare    = lightShare,
                              .extent        = extent,
                              .look          = developedLook(),
                              .frameRect     = m_framing.rect(m_viewAspect),
                              .blades        = m_stage.view.lens.blades,
                              .bladeRotation = m_stage.view.lens.bladeRotationDeg * scene::kDegree,
                              .hdr           = m_hdrMade ? m_hdr.view() : VK_NULL_HANDLE,
                              .hdrPeak       = m_hdrMade ? m_hdrOutput->levels.peak() : 0.0f};
  displayInputs(develop);
  m_develop.record(cmd, develop);
  nvvk::cmdImageMemoryBarrier(cmd, {.image         = m_output.image,
                                    .oldLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                    .newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT});
  if(m_hdrMade)
    m_hdr.keep(cmd, m_output.image, extent);  // before the overlays draw over the picture
  // what a capture of the picture reads (developed): the images the develop pass read above
  const nvvk::Image& stillImage = rained                                         ? m_rain.composed() :
                                  m_stillGuided && m_still.denoisedSamples() > 0 ? m_still.outputImage() :
                                                                                   m_light;
  m_developed = {.picture    = {m_output.image, m_output.format, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
                 .light      = {stillImage.image, stillImage.format, VK_IMAGE_LAYOUT_GENERAL},
                 .denoised   = {m_rrImages.output.image, m_rrImages.output.format, VK_IMAGE_LAYOUT_GENERAL},
                 .lightShare = lightShare,
                 .look       = developedLook(),
                 .frameRect  = m_framing.rect(m_viewAspect),
                 .extent     = extent,
                 .samples    = m_samples,
                 .maxSamples = maxSamples(),
                 .flat       = !showsLight(mode),
                 .lightScale = m_lightScale};
  return m_output.image;
}

void Renderer::recordSettle(VkCommandBuffer cmd) {
  if(!hasScene() || !m_scene->settles())
    return;
  // the last settle's times, once the GPU's are read back (record() polls them)
  if(m_settleLog && m_strandSettle.drawnTimed()) {
    m_settleLog = false;
    LOGI("Renderer: %u strands settled in %.1f s, %u frames; on the GPU, %s\n", m_scene->stats().settlingStrands,
         m_settleSeconds, m_settleFrames, m_strandSettle.times().c_str());
  }
  // turned on, it settles anew from as drawn; off, it goes back there
  const bool on = m_settings.settleHair;
  if(on != m_settleOn) {
    m_settleOn       = on;
    m_settledSeconds = 0.0;
    m_settleDone     = false;
    m_settleStarted  = std::chrono::steady_clock::now();
    m_compaction.reset();  // what was to be compacted is built again first
  } else if(m_settleDone)
    return;
  const bool fresh = m_settledSeconds == 0.0;
  // a settle anew waits for the edits to pause (one turned off goes back as drawn at once)
  if(fresh && on && std::chrono::steady_clock::now() - m_settleAsked < kSettleAfter)
    return;
  if(fresh) {
    m_settleStarted = std::chrono::steady_clock::now();
    m_strandSettle.resetTimes();
    m_settleFrames = 0;
  }
  ++m_settleFrames;
  const float ground = m_stage.surroundings.ground.mode != scene::Ground::Mode::Off ? m_sceneBounds.min.y : shaderio::kNoGround;
  if(!on) {
    m_strandSettle.record(cmd, *m_scene, 0, 0.0f, ground, true, StrandSettlePass::Draw::Full);
    m_settleDone = true;
    m_scene->setSettled(true);
    m_scene->setDrawnStyled(true);
    m_compaction.arm();
    lightChanged(false);
    return;
  }
  // this frame's steps, its ground the stage's, from as drawn on the first (a scene just built is);
  // drawn on the last, its BLASes built anew. Drawn as it settles (its live hair, as asked when it starts,
  // where someone watches the frames), a frame takes the steps of the time since the last and draws a
  // share of its strands each frame until then.
  m_settlePace.frame(fresh, m_settings.liveHair && m_scene->settlesLive(), !m_stillOnly && !m_unwatched);
  const uint32_t steps = m_settlePace.steps(m_frameGap, kSettleSeconds - m_settledSeconds);
  m_settledSeconds += double(steps) * double(shaderio::kSettleStep);
  m_settleDone = m_settledSeconds >= kSettleSeconds - kSettleEndSlack;
  if(fresh)
    m_scene->setSettled(false);  // the next scene built on it makes room for its builds
  using Draw       = StrandSettlePass::Draw;
  const Draw draw  = m_settleDone ? Draw::Full : m_settlePace.live() ? Draw::Live : Draw::None;
  const Draw drawn = m_strandSettle.record(cmd, *m_scene, steps, shaderio::kSettleStep, ground, fresh, draw);
  if(drawn == Draw::Live)
    m_scene->setDrawnStyled(false);  // its vertices hold the live hair's ribbons now, not the styled ones
  else if(draw == Draw::Live) {
    LOGW("Renderer: the moving hair's BLASes don't fit in GPU memory: it settles out of sight\n");
    m_settlePace.hide();  // the rest of this settle, said once
  }
  // the view as drawn is about to change: the moving view's frames, not samples of a still it drops
  lightChanged(false);
  if(m_settleDone) {
    m_settleSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_settleStarted).count();
    m_settleLog     = true;
    m_scene->setSettled(true);
    m_scene->setDrawnStyled(false);
    m_compaction.arm();  // once this frame is done
  }
}

void Renderer::putBackHair(VkCommandBuffer cmd) {
  // a settle anew to come (waiting for the edits to pause, or starting): the hair shows as styled meanwhile
  const bool anew = !m_settleDone && m_settledSeconds == 0.0;
  if(m_scene->settleBuilt() && !(anew && !m_scene->drawnStyled()))
    return;
  m_strandSettle.record(cmd, *m_scene, 0, 0.0f, shaderio::kNoGround, true, StrandSettlePass::Draw::Full);
  m_scene->setDrawnStyled(true);
  lightChanged(false);  // as the settle's last frame draws it
}

void Renderer::recordSample(VkCommandBuffer cmd, VkExtent2D extent) {
  const uint32_t cap = maxSamples();
  const uint32_t end = stillEndFor(cap, !m_stillGuided && stillDenoiserStarting(), kSamplesForStartingDenoiser);
  if(m_samples >= end)
    return;
  // a large picture's sample a band of rows a dispatch, the bands of a sample in order
  const uint32_t rows  = bandRows(extent);
  const uint32_t bands = bandCount(extent);
  if(m_samples == 0 && m_band == 0) {
    m_lightStarted = std::chrono::steady_clock::now();
    m_timer.resetTotal();
    m_develop.resetTimes();
    m_mostFrameSamples = 0;
    m_bands            = bands;
  }
  // as many as fit the display's frame, at this still's cost a band once the GPU has timed one
  const double   bandMs = m_timer.count() > 0 ? m_timer.totalMs() / m_timer.count() : 0.0;
  const uint32_t traced = m_pace.samples(bandMs, (end - m_samples) * bands - m_band);
  m_mostFrameSamples    = std::max(m_mostFrameSamples, (traced + bands - 1) / bands);

  // Display › Time's sums of this frame's samples, where it draws
  shaderio::PathFrame frame = pathFrame(extent, glm::vec2(0.0f));
  const bool          timed = displayDrawn() == DisplayMode::Time;
  if(timed)
    frame.pixelTimes = m_pixelTimeSums.begin(cmd);
  writeFrameData(cmd, frame);
  const StillDenoiser::Guides guides = m_stillGuided ? m_still.guides() : StillDenoiser::Guides{};
  const PathTracePass&        pass   = stillPass();
  PathTracePass::Inputs       in{.tlas             = hasScene() ? m_scene->tlas() : m_emptyTlas.accel,
                                 .light            = m_light.descriptor.imageView,
                                 .environment      = environmentImage(),
                                 .environmentTable = environmentMap().tableDescriptor(),
                                 .frame            = m_frameData.address,
                                 .extent           = extent,
                                 .rows             = rows,
                                 .textures         = hasScene() ? m_scene->textureSet() : VK_NULL_HANDLE,
                                 .diffuseAlbedo    = guides.diffuseAlbedo,
                                 .specularAlbedo   = guides.specularAlbedo,
                                 .normalRoughness  = guides.normalRoughness,
                                 .moments          = guides.moments,
                                 .depth            = guides.depth,
                                 .sky              = m_sky.set()};
  m_timer.begin(cmd);
  for(uint32_t i = 0; i < traced; ++i) {
    in.sample      = m_samples;
    in.guideSample = m_guideSamples;
    in.firstRow    = m_band * rows;
    pass.record(cmd, in);
    // each sample adds to the mean the last one left, and the denoiser and the develop pass read the last
    nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                           VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                           VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    if(++m_band < bands)
      continue;  // the sample's next band, before it counts
    m_band = 0;
    if(m_stillGuided)
      ++m_guideSamples;
    ++m_samples;
  }
  m_timer.end(cmd, traced);
  if(timed)
    m_pixelTimeSums.end(cmd, traced);

  if(m_samples == cap && m_band == 0 && traced > 0)
    LOGI(
        "Renderer: %u samples of each of %u x %u pixels in %.2f s, up to %u a frame%s; the GPU's path tracer %.2f ms a "
        "sample%s; its develop %s\n",
        cap, extent.width, extent.height,
        std::chrono::duration<double>(std::chrono::steady_clock::now() - m_lightStarted).count(), m_mostFrameSamples,
        bands > 1 ? std::format(", each in {} bands of {} rows", bands, rows).c_str() : "",
        m_timer.count() > 0 ? m_timer.totalMs() / m_timer.count() * double(bands) : 0.0,
        m_stillGuided ? std::format(", {} of them with its guides; denoised {} times, {:.2f} ms each", m_guideSamples,
                                    m_still.count(), m_still.meanMs())
                            .c_str() :
                        "",
        m_develop.times().c_str());
}

void Renderer::prepareStill(VkCommandBuffer cmd, VkExtent2D extent, bool ready, bool moving) {
  if(!ready || moving) {
    m_stillGuided = false;
    return;
  }
  if(m_stillGuided && (m_samples > 0 || m_band > 0))
    return;  // its guides go on with the still
  // partway through a large picture's sample: its guides begin with the next, or the bands traced before
  // them would have none of their first sample's (which each band's first writes rather than blends)
  if(m_band > 0)
    return;
  // a new still, or the denoiser come up midway: its guides begin, the light goes on; a finished
  // still adds no samples they could begin with
  if(m_samples >= maxSamples() || !m_still.ensure(cmd, m_rr, extent)) {
    m_stillGuided = false;  // a failure is said in the log: the still is shown as it is at this size
    return;
  }
  m_still.restart();
  m_guideSamples = 0;
  m_stillGuided  = true;
}

StillDenoiser::Still Renderer::stillOf(VkExtent2D extent) const {
  const scene::RayFrame ray = scene::rayFrame(m_stage.view, m_framing, extent.width, extent.height);
  return {.light        = {.image = m_light.image, .view = m_light.descriptor.imageView, .format = kLightFormat},
          .samples      = m_samples,
          .guideSamples = m_guideSamples,
          .maxSamples   = std::max(m_settings.stillSamples, m_samples),  // a cap lowered past it: this is its last
          .worldToView  = worldToViewOf(ray),
          .viewToClip   = viewToClipOf(ray),
          .keepThreshold = shaderio::stillKeepThreshold(m_settings.keepDetailNoise(), developedLook().toneMapExposure())};
}

bool Renderer::stillDenoiserStarting() const {
  const bool rrStarting    = !m_rrStarted && m_rrStarting.valid();
  const bool stillStarting = !m_stillStarted && m_stillStarting.valid();
  return denoiserMayStart(m_settings.stillDenoiser, showsLight(displayDrawn()), rrStarting, m_rrStarted, stillStarting);
}

bool Renderer::startedStillDenoiser() {
  if(m_stillStarted || !m_stillStarting.valid() || m_stillStarting.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    return m_stillStarted;
  const std::string error = m_stillStarting.get();
  m_stillStarted          = error.empty();
  if(!m_stillStarted)
    LOGE("Renderer: %s The still isn't denoised.\n", error.c_str());
  return m_stillStarted;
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
  if(m_rrImages.output.image && sameSize(m_rr.createdOutput(RayReconstruction::Network::Moving), extent))
    return true;
  const VkExtent2D in = m_rr.inputSize(extent, m_settings.dlssMode);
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
  if(r == VK_SUCCESS)  // which a capture may copy too (CaptureReadback)
    r = makeImage(*m_alloc, m_rrImages.output, kRrOutputFormat, kRrUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, extent);
  std::string error = r == VK_SUCCESS ? m_rr.create(RayReconstruction::Network::Moving, cmd, in, extent,
                                                    m_settings.dlssMode, m_settings.dlssPreset) :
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
  m_rrHistory     = false;
}

bool Renderer::recordDlssFrame(VkCommandBuffer cmd) {
  const VkExtent2D in     = m_rr.createdInput(RayReconstruction::Network::Moving);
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

  // the camera now, and in the last frame the network saw, which the motion is from, stills between
  // or not; none when it starts over anyway
  const scene::RayFrame  ray      = scene::rayFrame(m_stage.view, m_framing, in.width, in.height);
  const bool             follows  = m_rrHistory && !m_rrReset;
  const scene::RayFrame& previous = follows ? m_lastDlssRay : ray;
  shaderio::PathFrame    frame    = pathFrame(in, jitter);
  frame.fireflyClamp              = kFireflyClampMoving / skyExposureFactor();
  frame.maxBounces                = m_settings.movingBounceLimit();
  // textures read at the output's detail, not the input's: the network upscales them (NVIDIA's DLSS
  // guide's mip bias of log2(input / output)), and they don't sharpen when the view stops
  const VkExtent2D out = m_rr.createdOutput(RayReconstruction::Network::Moving);
  frame.pixelAngle *= float(in.height) / float(std::max(out.height, 1u));
  // the cone is the output's pixel now; the jitter moves a ray within the input's, out / in of those
  frame.cutoutCells =
      m_settings.steadyFarLeaves ? kCutoutCellPixels * float(std::max(out.height, 1u)) / float(std::max(in.height, 1u)) : 0.0f;
  frame.prevEye     = glm::vec4(previous.eye, 1.0f);
  frame.prevForward = glm::vec4(previous.forward, 0.0f);
  frame.prevRight   = glm::vec4(previous.right, 0.0f);
  frame.prevUp      = glm::vec4(previous.up, 0.0f);
  writeFrameData(cmd, frame);

  m_profiler.begin(cmd, FrameProfiler::Section::MovingTrace);
  m_dlssTimer.begin(cmd);
  m_pathTraceDlss.record(cmd, {.tlas             = hasScene() ? m_scene->tlas() : m_emptyTlas.accel,
                               .light            = m_rrImages.color.descriptor.imageView,
                               .environment      = environmentImage(),
                               .environmentTable = environmentMap().tableDescriptor(),
                               .frame            = m_frameData.address,
                               .sample           = m_dlssFrames,
                               .extent           = in,
                               .textures         = hasScene() ? m_scene->textureSet() : VK_NULL_HANDLE,
                               .diffuseAlbedo    = m_rrImages.diffuseAlbedo.descriptor.imageView,
                               .specularAlbedo   = m_rrImages.specularAlbedo.descriptor.imageView,
                               .normalRoughness  = m_rrImages.normalRoughness.descriptor.imageView,
                               .motion           = m_rrImages.motion.descriptor.imageView,
                               .depth            = m_rrImages.depth.descriptor.imageView,
                               .sky              = m_sky.set()});
  m_dlssTimer.end(cmd);
  m_profiler.end(cmd, FrameProfiler::Section::MovingTrace);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);

  // It goes on from its last frame whatever was drawn since: the motion is from that frame's camera,
  // and what motion can't describe (another scene, a size, its being turned on) sets m_rrReset. The
  // old renderer started over after any drawn frame it didn't see, its motion only a frame's: every
  // drag after a still began from noise.
  const RayReconstruction::Images images{
      .color           = rrImage(m_rrImages.color),
      .diffuseAlbedo   = rrImage(m_rrImages.diffuseAlbedo),
      .specularAlbedo  = rrImage(m_rrImages.specularAlbedo),
      .normalRoughness = rrImage(m_rrImages.normalRoughness),
      .motion          = rrImage(m_rrImages.motion),
      .depth           = rrImage(m_rrImages.depth),
      .output          = rrImage(m_rrImages.output),
  };
  m_profiler.begin(cmd, FrameProfiler::Section::MovingDenoise);
  std::string error =
      m_rr.evaluate(RayReconstruction::Network::Moving, cmd, images,
                    {.jitter = jitter, .worldToView = worldToViewOf(ray), .viewToClip = viewToClipOf(ray), .reset = !follows});
  m_profiler.end(cmd, FrameProfiler::Section::MovingDenoise);
  if(!error.empty()) {
    // the output holds nothing this frame: neither it nor the handoff from it is shown
    m_rrFailedAt = m_rr.createdOutput(RayReconstruction::Network::Moving);
    LOGE("Renderer: DLSS Ray Reconstruction: %s; the view is path traced without it at %u x %u\n", error.c_str(),
         m_rrFailedAt.width, m_rrFailedAt.height);
    m_lastFrameDlss = false;
    m_rrHistory     = false;
    m_handoff       = false;
    return false;
  }
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);

  m_rrReset       = false;
  m_lastFrameDlss = true;
  m_rrHistory     = true;
  m_lastDlssRay   = ray;
  m_handoff       = true;
  m_samples       = 0;  // the still starts when the network stops
  m_band          = 0;
  ++m_dlssFrames;
  return true;
}

void Renderer::writeFrameData(VkCommandBuffer cmd, const shaderio::PathFrame& frameData) {
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_READ_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
  vkCmdUpdateBuffer(cmd, m_frameData.buffer, 0, sizeof(frameData), &frameData);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  if(frameData.weather != 0)
    m_weatherBuffer.record(cmd, m_weather);  // the weather it points at (renderer_weather.cpp)
}

bool Renderer::ensureImages(VkExtent2D extent) {
  if(m_output.image && m_imageExtent.width == extent.width && m_imageExtent.height == extent.height)
    return true;
  vkQueueWaitIdle(m_device->queue().queue);  // earlier frames may still read the old ones
  m_alloc->destroyImage(m_light);
  m_alloc->destroyImage(m_output);
  m_hdr.release();  // made again at the new size by the next frame that is HDR
  m_imageExtent = {};

  VkResult r = makeImage(*m_alloc, m_light, kLightFormat, kLightUsage, extent);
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
  const scene::Lens&        lens   = m_stage.view.lens;
  using Background                 = scene::Environment::Background;

  // the physical sky turns with its sun, not by the rotation (renderer_sky.cpp)
  const bool      physical = m_skyDrawn;
  const glm::quat turn     = physical ? glm::quat(1.0f, 0.0f, 0.0f, 0.0f) :
                                        glm::angleAxis(env.rotationDeg * scene::kDegree, glm::vec3(0.0f, 1.0f, 0.0f));
  using Source             = scene::Environment::Source;
  // an image to light with: the studio's, one loaded (none yet: dark, as Source::None), or the sky's field
  const bool            hasImage = physical || env.source == Source::Studio || (env.source == Source::Image && m_image);
  const EnvironmentMap& image    = environmentMap();
  // the light mix's sky and sun (the scene's own lights and glow are mixed as it is flattened): an
  // image's tint the shader takes from envColor, a plain colour's here
  const scene::LightMix& mix     = m_stage.surroundings.mix;
  const glm::vec3        sky     = mix[scene::LightMix::Group::Sky].gain();
  const float            skyUp   = std::max({sky.x, sky.y, sky.z});
  const glm::vec3        skyTint = skyUp > 0.0f ? sky / skyUp : glm::vec3(0.0f);
  const glm::vec3 plain = env.source == Source::Plain ? env.plainColor * skyTint : hasImage ? skyTint : glm::vec3(0.0f);
  const float     blur =
      env.background == Background::Blurred && hasImage ?
          environmentBlur(env.blur, physical ? SKY_BAKE_WIDTH : image.width(), physical ? SKY_BAKE_HEIGHT : image.height()) :
          0.0f;
  // the ground: at the scene's lowest point, fading out over `fade` scene radii about its centre; with
  // no scene, at 0 and endless, as the app's empty stage
  const bool hasScene = this->hasScene();
  // (a planet's own ground takes the floor's place, and so does a meadow's or a forest's: floorDrawn)
  const scene::WorldDraw* world     = hasScene ? m_scene->world().get() : nullptr;
  const bool              hasGround = floorDrawn();
  const glm::vec3         centre    = hasScene ? m_sceneBounds.center() : glm::vec3(0.0f);
  const float             height    = hasScene ? m_sceneBounds.min.y : 0.0f;
  const float fadeRadius = hasScene && ground.fade > 0.0f ? std::max(m_sceneBounds.radius(), kMinSceneRadius) * ground.fade : 0.0f;
  // the sun's disk as 1 - cos of its half angle, as 2 sin^2 of half that, which keeps a small disk's: the
  // atmosphere's under the physical sky, where the sky's light (the moon's by night) is at its strength
  // against the atmosphere's and its colour is the air's (the shader's)
  const float     halfSin     = std::sin(0.5f * (physical ? m_sky.sunAngularRadius() : sun.halfAngle()));
  const float     oneMinusCos = 2.0f * halfSin * halfSin;
  const glm::vec3 sunGain     = mix[scene::LightMix::Group::Sun].gain();
  const glm::vec4 sunLight = physical ? glm::vec4(m_skyLight.sunScale * env.intensity * m_skyLight.lightScale * sunGain,
                                                  m_skyLight.sunScale > 0.0f ? 1.0f : 0.0f) :
                                        glm::vec4(sun.intensity * sun.color * sunGain, sun.on ? 1.0f : 0.0f);
  const scene::Look developed = developedLook();
  // a planet's sea and its bodies, or the land round the scene; the bodies lit by the physical sky's sun above
  // its air (sunScale is the sun's strength, 1 by moonlight: they are lit by the sun all the same), else by the
  // sun's own light
  shaderio::GpuWorld worldFrame =
      WorldFrame::withShadows(m_worldFrame.frame(m_stage.backdrop, world, sun, ray.eye, WorldFrame::skyHasWorld(env)),
                              m_settings.grassShadows);
  worldFrame.bodySun.w    = physical ? 1.0f : 0.0f;
  worldFrame.bodySunlight = glm::vec4(physical ? m_skyLight.sunScale * env.intensity * sunGain :
                                      sun.on   ? sun.intensity * sun.color * sunGain :
                                                 glm::vec3(0.0f),
                                      0.0f);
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
      .toSun           = glm::vec4(physical ? m_skyLight.toLight : sun.direction(), oneMinusCos),
      .sunIrradiance   = sunLight,
      .prevEye         = glm::vec4(ray.eye, 1.0f),  // no motion, unless a DLSS frame says otherwise
      .prevForward     = glm::vec4(ray.forward, 0.0f),
      .prevRight       = glm::vec4(ray.right, 0.0f),
      .prevUp          = glm::vec4(ray.up, 0.0f),
      .parts           = hasScene ? m_scene->partTable() : 0,  // nothing is hit without one
      .materials       = hasScene ? m_scene->materials() : 0,
      .size            = glm::uvec2(extent.width, extent.height),
      .envIntensity    = env.intensity * skyUp * (physical ? m_skyLight.lightScale : 1.0f),
      .envBlur         = blur,
      .groundRoughness = ground.roughness,
      .maxBounces      = m_settings.maxBounces,
      .fireflyClamp    = m_settings.bounceClampLevel() / skyExposureFactor(),
      .shadowShare     = m_settings.shadowRoulette ? kShadowShare : 0.0f,
      .jitter          = jitter,
      .depthNear       = kDepthNear,
      .depthFar        = kDepthFar,
      // the ray's direction spans 2 |up| / height a pixel at |forward| out
      .pixelAngle = 2.0f * glm::length(ray.up) / (float(std::max(extent.height, 1u)) * glm::length(ray.forward)),
      .aperture   = lens.apertureRadiusM(),
      .focusDistance =
          std::max(lens.focus == scene::Lens::Focus::Target ? glm::distance(m_stage.view.target, m_stage.view.eye) : lens.focusDistanceM,
                   scene::Lens::kNearestFocusM),
      .blades           = uint32_t(std::clamp(lens.blades, 0, scene::Lens::kMostBlades)),
      .bladeRotation    = lens.bladeRotationDeg * scene::kDegree,
      .lightCount       = hasScene ? m_scene->lightCount() : 0,
      .emitterCount     = hasScene ? m_scene->emitterCount() : 0,
      .lights           = hasScene ? m_scene->lights() : 0,
      .emitters         = hasScene ? m_scene->emitters() : 0,
      .instanceEmitters = hasScene ? m_scene->instanceEmitters() : 0,
      .lightProfiles    = hasScene ? m_scene->lightProfiles() : 0,
      // View › Display: Wire's red as bright before the tone map at any exposure
      .display        = pathView(displayDrawn()),
      .pixelTimeScale = m_pixelTimeScale,
      .pixelTimes     = 0,  // recordSample's, on a frame of Time's still
      .pixelTimeSlots = PixelTimeSums::kSlots,
      .wireScale      = 1.0f / std::max(developed.toneMapExposure() * m_lightScale, kLeastWireExposure),
      .flatExposure   = developed.exposure,
      .lightScale     = m_lightScale,
      .sky            = physical ? m_sky.frame() : 0,
      .weather        = hasWeather(m_weather) ? m_weatherBuffer.address() : 0,
      .world          = worldFrame,
  };
}

}  // namespace fv::render
