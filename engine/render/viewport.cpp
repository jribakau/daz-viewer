#include "engine/render/viewport.hpp"

#include "engine/render/device.hpp"
#include "engine/render/test_pattern.hpp"
#include "engine/io/gltf_import.hpp"
#include "engine/io/scene_file.hpp"

#include <nvutils/logger.hpp>

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <format>
#include <iterator>
#include <limits>
#include <memory>
#include <utility>

namespace fv::render {

namespace {
// How long the render thread sleeps between looks at a minimised window, and at most for an image
// from the swapchain, so that commands still run when nothing can be drawn.
constexpr auto     kIdleWait       = std::chrono::milliseconds(50);
constexpr uint64_t kAcquireTimeout = 100'000'000;  // 100 ms, in nanoseconds
// The share of a new frame time in the smoothed one the stats report.
constexpr double kFrameTimeSmoothing = 0.1;
// Frames left out of the longest frame logged at the end: the first ones wait on the swapchain's
// first images and the driver's first use of the pipeline, and would hide a hitch later on.
constexpr uint64_t kWarmUpFrames = 10;
// The 8-bit sRGB formats a Windows surface offers, which encode what is written to them
constexpr VkFormat kSrgbFormats[] = {VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_A8B8G8R8_SRGB_PACK32};

// What the user is told when `what` failed with `result` and the drawing stopped for good
std::string stoppedBy(std::string_view what, VkResult result) {
  return std::format("The viewport stopped drawing: {} failed ({}). Restart Figure Viewer to draw again.", what,
                     string_VkResult(result));
}

// The acquire errors no retry gets past: the GPU is gone, or the window's surface with it
bool isLost(VkResult result) {
  return result == VK_ERROR_DEVICE_LOST || result == VK_ERROR_SURFACE_LOST_KHR;
}
}  // namespace

std::string Viewport::start(Device& device, void* hwnd) {
  if(running())
    return {};
  // its loader and command queue were closed for good by stop()
  if(std::exchange(m_started, true))
    return "The viewport was stopped and can't be started again.";
  m_device              = &device;
  const VkInstance inst = device.context().getInstance();
  const VkDevice   dev  = device.context().getDevice();

  const VkWin32SurfaceCreateInfoKHR surfaceInfo{
      .sType     = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
      .hinstance = GetModuleHandleW(nullptr),
      .hwnd      = static_cast<HWND>(hwnd),
  };
  if(const VkResult r = vkCreateWin32SurfaceKHR(inst, &surfaceInfo, nullptr, &m_surface); r != VK_SUCCESS)
    return std::string("The viewport's Vulkan surface could not be made (") + string_VkResult(r) + ").";

  const VkCommandPoolCreateInfo poolInfo{
      .sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
      .flags            = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
      .queueFamilyIndex = device.queue().familyIndex,
  };
  if(const VkResult r = vkCreateCommandPool(dev, &poolInfo, nullptr, &m_transientPool); r != VK_SUCCESS) {
    stop();
    return std::string("The viewport's command pool could not be made (") + string_VkResult(r) + ").";
  }

  const nvvk::Swapchain::InitInfo swapchainInfo{
      .physicalDevice = device.context().getPhysicalDevice(),
      .device         = dev,
      .queue          = device.queue(),
      .surface        = m_surface,
      .cmdPool        = m_transientPool,
  };
  if(m_swapchain.init(swapchainInfo) != VK_SUCCESS) {
    stop();
    return "The GPU's queue cannot present to the viewport's window.";
  }
  std::string error = m_renderer.init(device);
  if(error.empty())
    error = m_builder.init(device);
  if(!error.empty()) {
    stop();
    return error;
  }
  LOGI("Viewport: scenes are built %s\n", m_builder.besideFrames() ? "on a queue of their own, beside the frames" :
                                                                     "on the render thread (the GPU has a single graphics queue)");

  m_thread = std::jthread([this](std::stop_token stop) { run(stop); });
  return {};
}

void Viewport::stop() {
  m_loader.stop();  // an import under way finishes first; what it would post is dropped below
  if(m_thread.joinable()) {
    m_commands.close();
    m_thread.request_stop();
    m_thread.join();
  }
  if(!m_device)
    return;
  // what the loader posted after the render thread's last look, a built scene among it, goes while
  // the allocator it was made with is still there
  {
    std::vector<std::function<void()>> dropped;
    m_commands.drain(dropped);
  }
  const VkDevice dev = m_device->context().getDevice();
  m_device->waitIdle();
  m_builder.deinit();
  m_renderer.deinit();
  destroyFrames();
  m_swapchain.deinit();
  if(m_transientPool)
    vkDestroyCommandPool(dev, m_transientPool, nullptr);
  if(m_surface)
    vkDestroySurfaceKHR(m_device->context().getInstance(), m_surface, nullptr);
  m_transientPool = VK_NULL_HANDLE;
  m_surface       = VK_NULL_HANDLE;
  m_extent        = {};
  m_device        = nullptr;
}

void Viewport::post(std::function<void()> command) {
  m_commands.post(std::move(command));
}

void Viewport::resized() {
  post([this] { m_swapchain.requestRebuild(); });
}

void Viewport::setVsync(bool on) {
  post([this, on] {
    if(m_vsync == on)
      return;
    m_vsync = on;
    m_swapchain.requestRebuild();
  });
}

void Viewport::stall(std::chrono::milliseconds duration) {
  post([this, duration] {
    const auto until = std::chrono::steady_clock::now() + duration;
    while(std::chrono::steady_clock::now() < until && !m_stop.stop_requested())
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
  });
}

void Viewport::load(const std::filesystem::path& path) {
  const std::string name = path.filename().string();
  {
    std::lock_guard lock(m_sceneMutex);
    m_sceneInfo.loadingName = name;
    m_sceneInfo.loading     = true;
    ++m_loadsUnderWay;
  }
  // the scene drawn keeps its name and counts until this one is drawn in its place
  auto finish = [this, name](std::string error, const GpuScene::Stats* stats, double importMs) {
    std::lock_guard lock(m_sceneMutex);
    m_sceneInfo.loading = --m_loadsUnderWay > 0;  // a file opened after this one is still on its way
    if(!error.empty())
      m_errors.push_back(std::move(error));
    if(stats) {
      m_sceneInfo.name      = name;
      m_sceneInfo.triangles = stats->triangles;
      m_sceneInfo.parts     = stats->parts;
      m_sceneInfo.blases    = stats->blases;
      m_sceneInfo.instances = stats->instances;
      m_sceneInfo.importMs  = importMs;
      m_sceneInfo.buildMs   = stats->buildMs;
    }
  };
  m_loader.post([this, path, finish] {
    const auto       started  = std::chrono::steady_clock::now();
    io::ImportResult imported = io::importGltf(path);
    const double importMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    if(!imported.ok()) {
      LOGW("Viewport: %s\n", imported.error.c_str());
      finish(imported.error, nullptr, importMs);
      return;
    }
    // std::function copies what it holds: the scene goes along shared, not copied
    auto scene = std::make_shared<scene::Scene>(std::move(imported.scene));
    auto build = [this, scene, finish, importMs] {
      auto gpu = std::make_shared<GpuScene>();
      if(std::string error = m_builder.build(*scene, *gpu); !error.empty()) {
        LOGW("Viewport: %s: %s\n", scene->name.c_str(), error.c_str());
        finish(scene->name + ": " + error, nullptr, importMs);
        return;
      }
      // read here, on the thread that built: the next build moves it on
      const VkSemaphoreSubmitInfo ready = m_builder.ready();
      post([this, gpu, ready, bounds = scene->bounds(), name = scene->name, finish, importMs] {
        m_renderer.setScene(gpu, bounds, ready, lastSubmittedFrame());
        const GpuScene::Stats& stats = gpu->stats();
        LOGI("Viewport: %s: %llu triangles in %u parts, %u BLASes, %u instances; imported in %.0f ms, built in %.0f ms\n",
             name.c_str(), static_cast<unsigned long long>(stats.triangles), stats.parts, stats.blases, stats.instances,
             importMs, stats.buildMs);
        finish({}, &stats, importMs);
      });
    };
    if(m_builder.besideFrames())
      build();  // here, on the loader
    else
      post(build);
  });
}

void Viewport::openSceneFile(const std::filesystem::path& path) {
  m_loader.post([this, path] {
    io::SceneFile file = io::readSceneFile(path);
    if(!file.ok()) {
      LOGW("Viewport: %s\n", file.error.c_str());
      std::lock_guard lock(m_sceneMutex);
      m_errors.push_back(std::move(file.error));  // the window shows it; the scene drawn stays
      return;
    }
    const std::string name = path.filename().string();
    for(const std::string& note : file.notes)
      LOGI("Viewport: %s: %s\n", name.c_str(), note.c_str());
    // what it doesn't give of the look and the lighting stays as it was
    post([this, view = file.view, look = std::move(file.look), lighting = std::move(file.lighting)] {
      if(view)
        m_renderer.setView(*view);
      scene::Look newLook = m_renderer.look();
      look.applyTo(newLook);
      m_renderer.setLook(newLook);
      scene::Lighting newLighting = m_renderer.lighting();
      lighting.applyTo(newLighting);
      m_renderer.setLighting(newLighting);
    });
  });
}

void Viewport::orbit(float dx, float dy) {
  post([this, dx, dy] { m_renderer.camera().orbit(dx, dy); });
}

void Viewport::pan(float dx, float dy, float viewWidth, float viewHeight) {
  post([this, dx, dy, viewWidth, viewHeight] { m_renderer.camera().pan(dx, dy, viewWidth, viewHeight); });
}

void Viewport::setFrameAspect(float aspect) {
  post([this, aspect] { m_renderer.setFrameAspect(aspect); });
}

void Viewport::dolly(float steps) {
  post([this, steps] { m_renderer.camera().dolly(steps); });
}

void Viewport::frameScene() {
  post([this] { m_renderer.frameScene(); });
}

Viewport::SceneInfo Viewport::sceneInfo() const {
  std::lock_guard lock(m_sceneMutex);
  return m_sceneInfo;
}

std::vector<std::string> Viewport::takeErrors() {
  std::lock_guard lock(m_sceneMutex);
  return std::exchange(m_errors, {});
}

std::string Viewport::failure() const {
  std::lock_guard lock(m_sceneMutex);
  return m_failure;
}

void Viewport::fail(std::string why) {
  LOGE("Viewport: %s\n", why.c_str());
  // what the loader posts from now on would never run: dropped as it comes, a built scene with it
  m_commands.close();
  std::lock_guard lock(m_sceneMutex);
  if(m_failure.empty())
    m_failure = std::move(why);
}

Viewport::Stats Viewport::stats() const {
  const int64_t presented = m_statPresentedNs.load(std::memory_order_relaxed);
  const int64_t now =
      std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  return {.frames       = m_statFrames.load(std::memory_order_relaxed),
          .frameMs      = m_statFrameMs.load(std::memory_order_relaxed),
          .width        = m_statWidth.load(std::memory_order_relaxed),
          .height       = m_statHeight.load(std::memory_order_relaxed),
          .sinceFrameMs = presented == 0 ? 0.0 : double(now - presented) * 1e-6};
}

VkExtent2D Viewport::surfaceExtent() const {
  VkSurfaceCapabilitiesKHR caps{};
  if(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_device->context().getPhysicalDevice(), m_surface, &caps) != VK_SUCCESS)
    return {};
  return caps.currentExtent;
}

void Viewport::run(std::stop_token stop) {
  m_stop                                         = stop;
  const auto                         started     = std::chrono::steady_clock::now();
  auto                               lastPresent = started;
  double                             longestMs   = 0;  // between two presents, after the warm-up: a hitch shows here
  std::vector<std::function<void()>> commands;

  while(!stop.stop_requested()) {
    commands.clear();
    m_commands.drain(commands);
    for(auto& command : commands)
      command();
    if(stop.stop_requested())
      break;

    // A minimised window has no size to make a swapchain at: wait for it to come back
    const VkExtent2D extent = surfaceExtent();
    if(extent.width == 0 || extent.height == 0) {
      m_statWidth  = 0;
      m_statHeight = 0;
      m_commands.waitFor(kIdleWait);
      continue;
    }

    if(m_frames.empty()) {
      if(const VkResult r = m_swapchain.initResources(m_extent, m_vsync); r != VK_SUCCESS) {
        // tried again each turn, as the window may come right: said once
        if(!std::exchange(m_reportedSwapchainError, true))
          LOGE("Viewport: the swapchain could not be made (%s)\n", string_VkResult(r));
        m_commands.waitFor(kIdleWait);
        continue;
      }
      if(const std::string error = createFrames(); !error.empty()) {
        fail(std::format("The viewport stopped drawing: {}. Restart Figure Viewer to draw again.", error));
        break;
      }
      const VkFormat format = m_swapchain.getImageFormat();
      LOGI("Viewport: drawing at %u x %u, %u swapchain images of %s, %zu frames in flight\n", m_extent.width,
           m_extent.height, m_swapchain.getImageCount(), string_VkFormat(format), m_frames.size());
      // the renderer encodes its picture as sRGB itself (Renderer, first_hit.slang): an sRGB swapchain
      // would encode it again
      if(std::ranges::contains(kSrgbFormats, format))
        LOGW("Viewport: the swapchain's format is sRGB: the picture is encoded twice and looks washed out\n");
    } else if(m_swapchain.needRebuilding() || extent.width != m_extent.width || extent.height != m_extent.height) {
      // reinitResources waits for the device to go idle, so every frame of the ring is done, and so
      // is every scene a frame replaced. vkDeviceWaitIdle needs every queue: the loader's builds wait.
      VkResult r = VK_SUCCESS;
      {
        std::lock_guard lock(m_device->queueLock());
        r = m_swapchain.reinitResources(m_extent, m_vsync);
      }
      if(r != VK_SUCCESS) {
        if(!std::exchange(m_reportedSwapchainError, true))
          LOGE("Viewport: the swapchain could not be made again (%s)\n", string_VkResult(r));
        m_commands.waitFor(kIdleWait);
        continue;
      }
      m_renderer.releaseRetired(std::numeric_limits<uint64_t>::max());
      if(m_swapchain.getFramesInFlight() != m_frames.size()) {
        destroyFrames();
        if(const std::string error = createFrames(); !error.empty()) {
          fail(std::format("The viewport stopped drawing: {}. Restart Figure Viewer to draw again.", error));
          break;
        }
      }
    }
    m_statWidth  = m_extent.width;
    m_statHeight = m_extent.height;

    const auto         now     = std::chrono::steady_clock::now();
    const FrameOutcome outcome = drawFrame(std::chrono::duration<double>(now - started).count());
    if(outcome == FrameOutcome::Failed)
      break;
    if(outcome == FrameOutcome::NotNow)
      continue;
    m_reportedSwapchainError = false;  // working again: a new error is worth saying

    const auto   presented = std::chrono::steady_clock::now();
    const double ms        = std::chrono::duration<double, std::milli>(presented - lastPresent).count();
    lastPresent            = presented;
    const double smoothed  = m_statFrameMs.load(std::memory_order_relaxed);
    m_statFrameMs.store(smoothed == 0 ? ms : smoothed + kFrameTimeSmoothing * (ms - smoothed), std::memory_order_relaxed);
    if(m_statFrames.fetch_add(1, std::memory_order_relaxed) >= kWarmUpFrames)
      longestMs = std::max(longestMs, ms);
    m_statPresentedNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(presented.time_since_epoch()).count(),
                            std::memory_order_relaxed);
  }

  m_device->waitIdle();
  LOGI("Viewport: stopped after %llu frames, the longest %.1f ms\n", static_cast<unsigned long long>(m_statFrames.load()), longestMs);
}

uint64_t Viewport::lastSubmittedFrame() const {
  if(m_frames.empty())
    return 0;
  return m_frames[(m_ring + m_frames.size() - 1) % m_frames.size()].signal;
}

// The frame ring, as nvapp's: one command pool and buffer a frame in flight, and one timeline
// semaphore whose value says which frames' GPU work is done. Slot i first signals i + N; it starts at
// N - 1 so the first N frames don't wait.
std::string Viewport::createFrames() {
  const VkDevice dev = m_device->context().getDevice();
  const uint32_t n   = m_swapchain.getFramesInFlight();

  VkSemaphoreTypeCreateInfo timelineInfo{
      .sType         = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
      .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
      .initialValue  = uint64_t(n) - 1,
  };
  const VkSemaphoreCreateInfo semaphoreInfo{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &timelineInfo};
  if(vkCreateSemaphore(dev, &semaphoreInfo, nullptr, &m_timeline) != VK_SUCCESS)
    return "the frame timeline semaphore could not be made";

  m_frames.resize(n);
  for(uint32_t i = 0; i < n; ++i) {
    Frame&                        frame = m_frames[i];
    const VkCommandPoolCreateInfo poolInfo{
        .sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = m_device->queue().familyIndex,
    };
    if(vkCreateCommandPool(dev, &poolInfo, nullptr, &frame.pool) != VK_SUCCESS)
      return "a frame's command pool could not be made";
    const VkCommandBufferAllocateInfo cmdInfo{
        .sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool        = frame.pool,
        .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    if(vkAllocateCommandBuffers(dev, &cmdInfo, &frame.cmd) != VK_SUCCESS)
      return "a frame's command buffer could not be made";
    frame.signal = i;
  }
  m_ring = 0;
  return {};
}

void Viewport::destroyFrames() {
  if(!m_device)
    return;
  const VkDevice dev = m_device->context().getDevice();
  for(Frame& frame : m_frames)
    if(frame.pool)
      vkDestroyCommandPool(dev, frame.pool, nullptr);  // frees its command buffer too
  m_frames.clear();
  if(m_timeline)
    vkDestroySemaphore(dev, m_timeline, nullptr);
  m_timeline = VK_NULL_HANDLE;
}

Viewport::FrameOutcome Viewport::drawFrame(double timeSeconds) {
  const VkDevice dev   = m_device->context().getDevice();
  Frame&         frame = m_frames[m_ring];
  // A failed call here leaves the frame ring in a state no later frame can trust: the drawing stops,
  // and the UI is told why, where nvvk's checks would end the process
  const auto stopped = [&](std::string_view what, VkResult result) {
    fail(stoppedBy(what, result));
    return FrameOutcome::Failed;
  };

  // the GPU work this slot last carried must be done before its pool and the image are reused
  const VkSemaphoreWaitInfo waitInfo{
      .sType          = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
      .semaphoreCount = 1,
      .pSemaphores    = &m_timeline,
      .pValues        = &frame.signal,
  };
  if(const VkResult r = vkWaitSemaphores(dev, &waitInfo, std::numeric_limits<uint64_t>::max()); r != VK_SUCCESS)
    return stopped("waiting for an earlier frame", r);
  uint64_t completed = 0;
  if(const VkResult r = vkGetSemaphoreCounterValue(dev, m_timeline, &completed); r != VK_SUCCESS)
    return stopped("reading which frames are done", r);
  m_renderer.releaseRetired(completed);

  const VkResult acquired = m_swapchain.acquireNextImage(dev, kAcquireTimeout);
  if(acquired == VK_ERROR_OUT_OF_DATE_KHR || acquired == VK_TIMEOUT || acquired == VK_NOT_READY)
    return FrameOutcome::NotNow;  // rebuilt next turn, or no image yet: run the commands and try again
  if(isLost(acquired))
    return stopped("taking a swapchain image", acquired);
  if(acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR) {
    if(!std::exchange(m_reportedSwapchainError, true))
      LOGE("Viewport: no swapchain image (%s)\n", string_VkResult(acquired));
    m_commands.waitFor(kIdleWait);
    return FrameOutcome::NotNow;
  }

  if(const VkResult r = vkResetCommandPool(dev, frame.pool, 0); r != VK_SUCCESS)
    return stopped("resetting a frame's commands", r);
  const VkCommandBufferBeginInfo beginInfo{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                           .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
  if(const VkResult r = vkBeginCommandBuffer(frame.cmd, &beginInfo); r != VK_SUCCESS)
    return stopped("starting a frame's commands", r);

  if(const VkImage picture = m_renderer.record(frame.cmd, m_extent))
    recordPresent(frame.cmd, picture);
  else
    recordTestPattern(frame.cmd, timeSeconds);
  if(const VkResult r = vkEndCommandBuffer(frame.cmd); r != VK_SUCCESS)
    return stopped("recording a frame", r);

  frame.signal += m_frames.size();
  // the swapchain image, and the first time a scene is drawn, its build on the loader's queue
  VkSemaphoreSubmitInfo waits[2]  = {{
      .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
      .semaphore = m_swapchain.getAcquireSemaphore(),
      .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
  }};
  uint32_t              waitCount = 1;
  if(const auto sceneWait = m_renderer.takeSceneWait())
    waits[waitCount++] = *sceneWait;
  const VkSemaphoreSubmitInfo signals[] = {
      {
          .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
          .semaphore = m_swapchain.getPresentSemaphore(),
          .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
      },
      {
          .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
          .semaphore = m_timeline,
          .value     = frame.signal,
          .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
      },
  };
  const VkCommandBufferSubmitInfo cmdInfo{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = frame.cmd};
  const VkSubmitInfo2 submit{
      .sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
      .waitSemaphoreInfoCount   = waitCount,
      .pWaitSemaphoreInfos      = waits,
      .commandBufferInfoCount   = 1,
      .pCommandBufferInfos      = &cmdInfo,
      .signalSemaphoreInfoCount = uint32_t(std::size(signals)),
      .pSignalSemaphoreInfos    = signals,
  };
  if(const VkResult r = vkQueueSubmit2(m_device->queue().queue, 1, &submit, VK_NULL_HANDLE); r != VK_SUCCESS)
    return stopped("submitting a frame", r);

  m_swapchain.presentFrame(m_device->queue().queue);
  m_ring = (m_ring + 1) % uint32_t(m_frames.size());
  return FrameOutcome::Presented;
}

void Viewport::recordPresent(VkCommandBuffer cmd, VkImage picture) {
  m_swapchain.cmdTransitionImageForOverwrite(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  const VkImageBlit region{
      .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
      .srcOffsets     = {{0, 0, 0}, {int32_t(m_extent.width), int32_t(m_extent.height), 1}},
      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
      .dstOffsets     = {{0, 0, 0}, {int32_t(m_extent.width), int32_t(m_extent.height), 1}},
  };
  // the same size: a copy that converts the picture's format to the swapchain's
  vkCmdBlitImage(cmd, picture, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_swapchain.getImage(),
                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_NEAREST);
  m_swapchain.cmdTransitionImageForPresent(cmd);
}

void Viewport::recordTestPattern(VkCommandBuffer cmd, double timeSeconds) {
  m_swapchain.cmdTransitionImageForOverwrite(cmd, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL);
  const VkRenderingAttachmentInfo color{
      .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
      .imageView   = m_swapchain.getImageView(),
      .imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
      .loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR,
      .storeOp     = VK_ATTACHMENT_STORE_OP_STORE,
      .clearValue  = {.color = {{kTestPatternBackground[0], kTestPatternBackground[1], kTestPatternBackground[2],
                                 kTestPatternBackground[3]}}},
  };
  const VkRenderingInfo renderingInfo{
      .sType                = VK_STRUCTURE_TYPE_RENDERING_INFO,
      .renderArea           = {{0, 0}, m_extent},
      .layerCount           = 1,
      .colorAttachmentCount = 1,
      .pColorAttachments    = &color,
  };
  vkCmdBeginRendering(cmd, &renderingInfo);
  for(const PatternRect& rect : testPattern(m_extent.width, m_extent.height, timeSeconds)) {
    const VkClearAttachment attachment{
        .aspectMask      = VK_IMAGE_ASPECT_COLOR_BIT,
        .colorAttachment = 0,
        .clearValue      = {.color = {{rect.color[0], rect.color[1], rect.color[2], rect.color[3]}}},
    };
    const VkClearRect clearRect{.rect = {{rect.x, rect.y}, {rect.width, rect.height}}, .baseArrayLayer = 0, .layerCount = 1};
    vkCmdClearAttachments(cmd, 1, &attachment, 1, &clearRect);
  }
  vkCmdEndRendering(cmd);
  m_swapchain.cmdTransitionImageForPresent(cmd);
}

}  // namespace fv::render
