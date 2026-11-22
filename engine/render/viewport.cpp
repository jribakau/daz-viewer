#include "engine/render/viewport.hpp"

#include "engine/render/device.hpp"
#include "engine/render/images.hpp"
#include "engine/render/picture.hpp"
#include "engine/render/test_pattern.hpp"

#include <nvutils/logger.hpp>
#include <nvvk/barriers.hpp>

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <format>
#include <future>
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
// How often the build thread looks whether the render thread stopped, while it waits for it to free the
// scenes drawn: the render thread takes the drop within a frame, unless it stopped for good
constexpr auto kDropPoll = std::chrono::milliseconds(50);
// The share of a new frame time in the smoothed one the stats report.
constexpr double kFrameTimeSmoothing = 0.1;
// Frames left out of the longest frame logged at the end: the first ones wait on the swapchain's
// first images and the driver's first use of the pipeline, and would hide a hitch later on.
constexpr uint64_t kWarmUpFrames = 10;
// The 8-bit sRGB formats a Windows surface offers, which encode what is written to them
constexpr VkFormat kSrgbFormats[] = {VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_A8B8G8R8_SRGB_PACK32};
// What shows about a picture of a size of its own scaled to fit the window: a dark grey, as the swapchain
// takes it (sRGB-encoded already), darker than any panel so the picture's edge reads
constexpr VkClearColorValue kLetterbox = {{0.08f, 0.08f, 0.08f, 1.0f}};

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
  m_window              = hwnd;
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
  if(std::string error = m_builder.init(device); !error.empty()) {
    stop();
    return error;
  }
  m_capture.init(device.allocator());
  LOGI("Viewport: scenes are built %s\n", m_builder.besideFrames() ? "on a queue of their own, beside the frames" :
                                                                     "on the render thread (the GPU has a single graphics queue)");

  m_thread = std::jthread([this](std::stop_token stop) { run(stop); });
  return {};
}

void Viewport::stop() {
  m_buildThread.stop();  // a build under way finishes first; what it would post is dropped below
  if(m_thread.joinable()) {
    m_commands.close();
    m_thread.request_stop();
    m_thread.join();
  }
  if(!m_device)
    return;
  // what the build thread posted after the render thread's last look, a built scene among it, goes while
  // the allocator it was made with is still there
  {
    std::vector<std::function<void()>> dropped;
    m_commands.drain(dropped);
  }
  const VkDevice dev = m_device->context().getDevice();
  m_device->waitIdle();
  m_capture.deinit();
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

void Viewport::setSettings(const RenderSettings& settings) {
  post([this, settings] {
    m_renderer.setSettings(settings);
    m_pacer.setLimit(settings.frameLimit);
    // HDR's: the display looked at again and the swapchain asked for its format, HDR tried again
    const RenderSettings s = settings.sanitized();
    if(m_hdrWanted != s.hdrDisplay || m_hdrSignal != s.hdrSignal || m_hdrPaperWhite != s.hdrPaperWhite || m_hdrPeak != s.hdrPeak) {
      m_hdrWanted     = s.hdrDisplay;
      m_hdrSignal     = s.hdrSignal;
      m_hdrPaperWhite = s.hdrPaperWhite;
      m_hdrPeak       = s.hdrPeak;
      m_hdrFailed     = false;
      checkDisplay(true);
    }
    if(m_vsync == settings.vsync)
      return;
    m_vsync = settings.vsync;
    if(!m_frames.empty())  // made already: again, presenting the other way (before, it is made so)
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

void Viewport::setScene(std::shared_ptr<const scene::RenderScene> scene, const scene::Bounds& bounds, std::function<void(Built)> done) {
  if(!running())
    return;
  m_buildsOnTheWay.fetch_add(1);
  auto build = [this, scene = std::move(scene), bounds, done = std::move(done)] {
    auto gpu     = std::make_shared<GpuScene>();
    bool dropped = false;  // the scene drawn was freed to make room for this one
    if(std::string error = m_builder.build(
           scene, gpu, [&] { return dropped = dropDrawnScene(); }, m_imagesToCome.load(std::memory_order_relaxed));
       !error.empty()) {
      if(dropped)  // the picture held is of a scene gone: the stage is drawn empty
        post([this] { m_renderer.dropScene(lastSubmittedFrame(), false); });
      m_buildsOnTheWay.fetch_sub(1);
      done({.error = std::move(error), .dropped = dropped});
      return;
    }
    // read here, on the thread that built: the next build moves it on
    const VkSemaphoreSubmitInfo ready      = m_builder.ready();
    const GpuScene::Stats       stats      = gpu->stats();
    const bool                  polishable = gpu->polishable();
    // the scene moves into the renderer, so the command holds none once it has run: a drop that runs
    // after it frees it
    post([this, gpu = std::move(gpu), ready, bounds, done, stats, polishable]() mutable {
      m_renderer.setScene(std::move(gpu), bounds, ready, lastSubmittedFrame());
      m_drawnBounds = bounds;
      m_polishAt.reset();
      if(polishable)
        m_polishAt = std::chrono::steady_clock::now() + kPolishDelay;
      m_buildsOnTheWay.fetch_sub(1);
      done({.stats = stats});
    });
  };
  if(m_builder.besideFrames())
    m_buildThread.post(std::move(build));
  else
    post(std::move(build));  // a GPU with a single graphics queue: on the render thread
}

bool Viewport::dropDrawnScene() {
  if(!m_builder.besideFrames()) {  // the build runs on the render thread: here
    dropScenesHeld();
    return true;
  }
  auto              ran  = std::make_shared<std::promise<void>>();
  std::future<void> done = ran->get_future();
  post([this, ran] {
    dropScenesHeld();
    ran->set_value();
  });
  // a command dropped unrun (the queue closed) breaks its promise; one the render thread will never
  // take, as it stopped after a failure, is given up on
  while(done.wait_for(kDropPoll) == std::future_status::timeout)
    if(m_commands.closed())
      return false;
  try {
    done.get();
    return true;
  } catch(const std::future_error&) {
    return false;
  }
}

void Viewport::polishWhenDue() {
  if(!m_polishAt || std::chrono::steady_clock::now() < *m_polishAt || m_buildsOnTheWay.load() > 0)
    return;
  m_polishAt.reset();
  m_buildsOnTheWay.fetch_add(1);
  auto polish = [this, bounds = m_drawnBounds] {
    // an edit sent since goes first, and is polished in its turn
    auto gpu = std::make_shared<GpuScene>();
    if(m_buildsOnTheWay.load() > 1 || !m_builder.polish(gpu, m_imagesToCome.load(std::memory_order_relaxed))) {
      m_buildsOnTheWay.fetch_sub(1);
      return;
    }
    const VkSemaphoreSubmitInfo ready = m_builder.ready();
    post([this, gpu = std::move(gpu), ready, bounds]() mutable {
      m_renderer.setScene(std::move(gpu), bounds, ready, lastSubmittedFrame());
      m_buildsOnTheWay.fetch_sub(1);
    });
  };
  if(m_builder.besideFrames())
    m_buildThread.post(std::move(polish));
  else
    polish();  // a GPU with a single graphics queue builds on the render thread: here, once, as the edits stop
}

void Viewport::dropScenesHeld() {
  const uint64_t last = lastSubmittedFrame();
  m_renderer.dropScene(last, true);
  // the frames in flight read the scene: they finish first (a GPU lost fails the next frame's wait)
  if(!m_frames.empty()) {
    const VkSemaphoreWaitInfo wait{
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &m_timeline, .pValues = &last};
    (void)vkWaitSemaphores(m_device->context().getDevice(), &wait, std::numeric_limits<uint64_t>::max());
  }
  m_renderer.releaseRetired(last);
}

void Viewport::setStage(const scene::Stage& stage) {
  post([this, stage, sent = std::chrono::steady_clock::now()] {
    m_renderer.setStage(stage);
    // its frame's present says how long it took to show; one sent before the first frame waited for the
    // renderer to start, not for a frame
    if(!m_stageSent && m_statFrames.load(std::memory_order_relaxed) > 0)
      m_stageSent = sent;
  });
}

void Viewport::setEnvironmentImage(std::shared_ptr<const scene::EnvironmentImage> image, std::function<void(std::string)> done) {
  if(!running())
    return;
  if(image->width == 0 || image->height == 0 || image->pixels.size() != size_t(image->width) * image->height) {
    done(std::format("the environment image is {} pixels for {} x {}", image->pixels.size(), image->width, image->height));
    return;
  }
  // its alias table takes passes over every texel: on the build thread, which only the CPU's
  // part of a scene's build keeps busy, not on the render thread's frames
  m_buildThread.post([this, image = std::move(image), done = std::move(done)] {
    const auto started = std::chrono::steady_clock::now();
    auto sampling = std::make_shared<const EnvironmentSampling>(environmentSampling(image->pixels, image->width, image->height));
    LOGI("Viewport: the environment image's sampling made in %.0f ms\n",
         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
    post([this, sampling, width = image->width, height = image->height, done] {
      done(m_renderer.setEnvironmentImage(*sampling, width, height, lastSubmittedFrame()));
    });
  });
}

void Viewport::setFraming(const scene::Framing& framing) {
  post([this, framing] {
    m_framing = framing;
    if(!m_pictureSize)  // a picture of a size of its own is framed by its own shape
      m_renderer.setFraming(framing);
  });
}

void Viewport::setPictureSize(std::optional<VkExtent2D> size) {
  post([this, size] {
    m_pictureSize = size;
    m_statPictureFailed.store(false, std::memory_order_relaxed);
    m_renderer.setStillOnly(size.has_value());
    m_renderer.setFraming(size ? scene::Framing{} : m_framing);
  });
}

void Viewport::setUnwatched(bool unwatched) {
  post([this, unwatched] { m_renderer.setUnwatched(unwatched); });
}

void Viewport::capture(CaptureKind kind, std::function<void(Capture)> done, std::optional<glm::vec2> at) {
  if(!running())
    return;
  post([this, kind, done = std::move(done), at] { m_capture.request(kind, done, at); });
}

void Viewport::pick(glm::vec2 at, std::function<void(Pick)> done) {
  if(!running())
    return;
  post([this, at, done = std::move(done)] { m_renderer.pick(at, done); });
}

void Viewport::setSelection(uint32_t prop) {
  post([this, prop] { m_renderer.select(prop); });
}

void Viewport::setGizmo(scene::Gizmo gizmo) {
  post([this, gizmo = std::move(gizmo)]() mutable { m_renderer.setGizmo(std::move(gizmo)); });
}

void Viewport::setMarkers(std::vector<scene::Marker> markers) {
  post([this, markers = std::move(markers)]() mutable { m_renderer.setMarkers(std::move(markers)); });
}

void Viewport::setGrid(bool shown) {
  post([this, shown] { m_renderer.showGrid(shown); });
}

std::string Viewport::failure() const {
  std::lock_guard lock(m_failureMutex);
  return m_failure;
}

void Viewport::fail(std::string why) {
  LOGE("Viewport: %s\n", why.c_str());
  // what the loader posts from now on would never run: dropped as it comes, a built scene with it
  m_commands.close();
  std::lock_guard lock(m_failureMutex);
  if(m_failure.empty())
    m_failure = std::move(why);
}

Viewport::Stats Viewport::stats() const {
  const int64_t presented = m_statPresentedNs.load(std::memory_order_relaxed);
  const int64_t now =
      std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  const Rest               rest       = m_statRest.load(std::memory_order_relaxed);
  bool                     hdrDisplay = false;
  std::optional<HdrOutput> hdr;
  scene::CloudReading      clouds;
  {
    std::lock_guard lock(m_statMutex);
    hdrDisplay = m_statHdrDisplay;
    hdr        = m_statHdr;
    clouds     = m_statCloudReading;
  }
  return {.frames             = m_statFrames.load(std::memory_order_relaxed),
          .frameMs            = m_statFrameMs.load(std::memory_order_relaxed),
          .width              = m_statWidth.load(std::memory_order_relaxed),
          .height             = m_statHeight.load(std::memory_order_relaxed),
          .sinceFrameMs       = presented == 0 ? 0.0 : double(now - presented) * 1e-6,
          .samples            = m_statSamples.load(std::memory_order_relaxed),
          .maxSamples         = m_statMaxSamples.load(std::memory_order_relaxed),
          .traceMs            = m_statTraceMs.load(std::memory_order_relaxed),
          .denoisedFromWidth  = m_statDenoisedFromWidth.load(std::memory_order_relaxed),
          .denoisedFromHeight = m_statDenoisedFromHeight.load(std::memory_order_relaxed),
          .stillDenoisedFrom  = m_statStillDenoisedFrom.load(std::memory_order_relaxed),
          .idle               = rest == Rest::Finished || rest == Rest::Held,
          .held               = rest == Rest::Held,
          .inputMs            = m_statInputMs.load(std::memory_order_relaxed),
          .inputLastMs        = m_statInputLastMs.load(std::memory_order_relaxed),
          .inputSamples       = m_statInputSamples.load(std::memory_order_relaxed),
          .waiting            = rest == Rest::Waiting,
          .display            = m_statDisplay.load(std::memory_order_relaxed),
          .displayNote        = m_statDisplayNote.load(std::memory_order_relaxed),
          .hdrDisplay         = hdrDisplay,
          .hdr                = hdr.has_value(),
          .hdrSignal          = hdr ? hdr->signal : RenderSettings::HdrSignal::ScRgb,
          .hdrLevels          = hdr ? hdr->levels : HdrLevels{},
          .pictureWidth       = m_statPictureWidth.load(std::memory_order_relaxed),
          .pictureHeight      = m_statPictureHeight.load(std::memory_order_relaxed),
          .pictureFailed      = m_statPictureFailed.load(std::memory_order_relaxed),
          .cloudReading       = clouds};
}

VkExtent2D Viewport::surfaceExtent() const {
  VkSurfaceCapabilitiesKHR caps{};
  if(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_device->context().getPhysicalDevice(), m_surface, &caps) != VK_SUCCESS)
    return {};
  return caps.currentExtent;
}

void Viewport::run(std::stop_token stop) {
  m_stop = stop;
  // the renderer is made here, not on the UI thread: a driver compiling the path tracer for the first
  // time (after a shader or a driver changed) takes a second or more. What is posted meanwhile waits.
  if(std::string error = m_renderer.init(*m_device); !error.empty()) {
    fail(std::format("{} The viewport can't draw: restart Figure Viewer to try again.", error));
    return;
  }
  const auto started = std::chrono::steady_clock::now();
  m_lastPresent      = started;
  m_longestMs        = 0;
  std::vector<std::function<void()>> commands;
  // the picture settled: the GPU rests on it, finished or held while a scene builds (Stats::held), and the
  // gap until the next frame isn't the display's
  const auto rest = [this] {
    const Rest resting = m_renderer.holding() ? Rest::Held : m_renderer.waiting() ? Rest::Waiting : Rest::Finished;
    if(m_statRest.exchange(resting, std::memory_order_relaxed) == Rest::Drawing)
      m_renderer.idled();
  };

  while(!stop.stop_requested()) {
    // the frame limit's slot, before the commands are taken: the frame draws the latest of them
    m_pacer.waitUntil(m_pacer.nextStart(std::chrono::steady_clock::now()));
    commands.clear();
    m_commands.drain(commands);
    for(auto& command : commands)
      command();
    if(stop.stop_requested())
      break;
    bool changed = !commands.empty();  // what a command did is drawn, whatever it was
    polishWhenDue();

    // A minimised window has no size to make a swapchain at: wait for it to come back
    const VkExtent2D extent = surfaceExtent();
    if(extent.width == 0 || extent.height == 0) {
      m_statWidth  = 0;
      m_statHeight = 0;
      // a picture of a size of its own is drawn all the same, offscreen, once there are frames to draw it
      // with: an image rendered goes on while the window is minimised
      if(m_pictureSize && !m_frames.empty()) {
        if(!changed && m_capture.idle() && m_renderer.settled()) {
          rest();
          m_commands.waitFor(kIdleWait);
          continue;
        }
        m_statRest.store(Rest::Drawing, std::memory_order_relaxed);
        const auto now = std::chrono::steady_clock::now();
        if(drawFrame(std::chrono::duration<double>(now - started).count(), false) == FrameOutcome::Failed)
          break;
        countFrame(std::chrono::steady_clock::now());
        continue;
      }
      m_stageSent.reset();  // shown once the window is back: no measure of how fast
      m_commands.waitFor(kIdleWait);
      continue;
    }

    checkDisplay(false);  // HDR or SDR, as the display is now: a swapchain made again below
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
      changed               = true;
      const VkFormat format = m_swapchain.getImageFormat();
      LOGI("Viewport: drawing at %u x %u, %u swapchain images of %s, %zu frames in flight\n", m_extent.width,
           m_extent.height, m_swapchain.getImageCount(), string_VkFormat(format), m_frames.size());
      // the renderer encodes its picture as sRGB itself (Renderer, develop.slang): an sRGB swapchain
      // would encode it again
      if(std::ranges::contains(kSrgbFormats, format))
        LOGW("Viewport: the swapchain's format is sRGB: the picture is encoded twice and looks washed out\n");
    } else if(m_swapchain.needRebuilding() || extent.width != m_extent.width || extent.height != m_extent.height) {
      // reinitResources waits for the device to go idle, so every frame of the ring is done, and so
      // is every scene a frame replaced. vkDeviceWaitIdle needs every queue: the scene builds wait.
      VkResult r = VK_SUCCESS;
      {
        std::lock_guard lock(m_device->queueLock());
        r = m_swapchain.reinitResources(m_extent, m_vsync);
      }
      if(r != VK_SUCCESS) {
        if(hdrSignalOf(m_swapchain.getSurfaceFormat().surfaceFormat.colorSpace) && !m_hdrFailed) {
          // not in HDR, it seems: SDR from now on, until the settings change
          LOGW("Viewport: an HDR swapchain could not be made (%s): the picture is sent in SDR\n", string_VkResult(r));
          m_hdrFailed = true;
          checkDisplay(true);
          continue;
        }
        if(!std::exchange(m_reportedSwapchainError, true))
          LOGE("Viewport: the swapchain could not be made again (%s)\n", string_VkResult(r));
        m_commands.waitFor(kIdleWait);
        continue;
      }
      changed = true;
      m_renderer.releaseRetired(std::numeric_limits<uint64_t>::max());
      m_capture.poll(std::numeric_limits<uint64_t>::max());  // done too, before a new timeline counts anew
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
    changed      = setRendererHdr() || changed;

    // a finished picture isn't drawn again until something changes it: the GPU rests rather than
    // presenting the same image at the display's rate (or flat out, without vsync or a frame limit); so
    // too a still that waits for its denoiser to start, which a look each kIdleWait takes up
    if(!changed && m_capture.idle() && m_renderer.settled()) {
      rest();
      m_commands.waitFor(kIdleWait);
      continue;
    }
    m_statRest.store(Rest::Drawing, std::memory_order_relaxed);

    const auto         now     = std::chrono::steady_clock::now();
    const FrameOutcome outcome = drawFrame(std::chrono::duration<double>(now - started).count());
    if(outcome == FrameOutcome::Failed)
      break;
    if(outcome == FrameOutcome::NotNow)
      continue;
    m_reportedSwapchainError = false;  // working again: a new error is worth saying
    countFrame(std::chrono::steady_clock::now());
  }

  m_device->waitIdle();
  LOGI("Viewport: stopped after %llu frames, the longest %.1f ms\n", static_cast<unsigned long long>(m_statFrames.load()), m_longestMs);
}

void Viewport::countFrame(std::chrono::steady_clock::time_point presented) {
  const double ms       = std::chrono::duration<double, std::milli>(presented - m_lastPresent).count();
  m_lastPresent         = presented;
  const double smoothed = m_statFrameMs.load(std::memory_order_relaxed);
  m_statFrameMs.store(smoothed == 0 ? ms : smoothed + kFrameTimeSmoothing * (ms - smoothed), std::memory_order_relaxed);
  if(m_statFrames.fetch_add(1, std::memory_order_relaxed) >= kWarmUpFrames)
    m_longestMs = std::max(m_longestMs, ms);
  m_statPresentedNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(presented.time_since_epoch()).count(),
                          std::memory_order_relaxed);
  m_history.add(ms, m_renderer.profiler().times().lastFrameGpuMs);
  if(const auto sent = std::exchange(m_stageSent, std::nullopt)) {
    const double input = std::chrono::duration<double, std::milli>(presented - *sent).count();
    const double was   = m_statInputMs.load(std::memory_order_relaxed);
    m_statInputMs.store(m_statInputSamples.fetch_add(1, std::memory_order_relaxed) == 0 ? input : was + kFrameTimeSmoothing * (input - was),
                        std::memory_order_relaxed);
    m_statInputLastMs.store(input, std::memory_order_relaxed);
  }
  m_statSamples.store(m_renderer.samples(), std::memory_order_relaxed);
  m_statMaxSamples.store(m_renderer.maxSamples(), std::memory_order_relaxed);
  m_statTraceMs.store(m_renderer.traceMs(), std::memory_order_relaxed);
  const VkExtent2D denoisedFrom = m_renderer.denoisedFrom();
  m_statDenoisedFromWidth.store(denoisedFrom.width, std::memory_order_relaxed);
  m_statDenoisedFromHeight.store(denoisedFrom.height, std::memory_order_relaxed);
  m_statStillDenoisedFrom.store(m_renderer.stillDenoisedFrom(), std::memory_order_relaxed);
  const VkExtent2D picture = m_pictureSize.value_or(m_extent);
  m_statPictureWidth.store(picture.width, std::memory_order_relaxed);
  m_statPictureHeight.store(picture.height, std::memory_order_relaxed);
  m_imagesToCome.store(m_renderer.imagesToCome(picture), std::memory_order_relaxed);
  m_statDisplay.store(m_renderer.displayDrawn(), std::memory_order_relaxed);
  m_statDisplayNote.store(m_renderer.displayNote(), std::memory_order_relaxed);
  if(const std::optional<PixelTimeReading> reading = m_renderer.takePixelTimes()) {
    std::vector<PixelTimeShare> shares = reading->shares(kPixelTimeParts);
    std::lock_guard             lock(m_statMutex);
    m_pixelTimes = std::move(shares);
  }
  {
    std::lock_guard lock(m_statMutex);
    m_statCloudReading = m_renderer.cloudReading();
  }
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

Viewport::FrameOutcome Viewport::drawFrame(double timeSeconds, bool presented) {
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
  m_capture.poll(completed);

  const VkResult acquired = presented ? m_swapchain.acquireNextImage(dev, kAcquireTimeout) : VK_SUCCESS;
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

  FrameProfiler& profiler = m_renderer.profiler();
  profiler.beginFrame(frame.cmd);
  // the window's size, or a picture's of its own (setPictureSize)
  const VkExtent2D pictureExtent = m_pictureSize.value_or(m_extent);
  if(const VkImage picture = m_renderer.record(frame.cmd, pictureExtent)) {
    if(!m_capture.idle()) {
      const auto timed = profiler.scope(frame.cmd, FrameProfiler::Section::Capture);
      m_capture.record(frame.cmd, m_renderer.developed());  // a test pattern's frame is no picture: they wait
    }
    if(!m_pictureSize)
      m_renderer.recordSelection(frame.cmd);  // after the capture's copy: a saved picture has no outline
    if(presented) {
      const auto    timed = profiler.scope(frame.cmd, FrameProfiler::Section::Present);
      const VkImage shown = m_renderer.recordOutput(frame.cmd);  // the HDR picture, where frames are HDR
      if(hdrSignalOf(m_swapchain.getSurfaceFormat().surfaceFormat.colorSpace) && !m_renderer.hdrShown() && !m_hdrFailed) {
        m_hdrFailed    = true;  // its images couldn't be made (said in the log): SDR from the next turn
        m_displayAsked = {};
      }
      recordPresent(frame.cmd, shown, pictureExtent);
    }
  } else {
    // its images couldn't be made at its size: said in the log, and the user told (Stats::pictureFailed)
    if(m_pictureSize)
      m_statPictureFailed.store(true, std::memory_order_relaxed);
    if(presented)
      recordTestPattern(frame.cmd, timeSeconds);
  }
  profiler.endFrame(frame.cmd);
  if(const VkResult r = vkEndCommandBuffer(frame.cmd); r != VK_SUCCESS)
    return stopped("recording a frame", r);

  frame.signal += m_frames.size();
  m_capture.submitted(frame.signal);
  m_renderer.submitted(frame.signal);
  // the swapchain image, and the first time a scene is drawn, its build on the build thread's queue
  VkSemaphoreSubmitInfo waits[2]  = {};
  uint32_t              waitCount = 0;
  if(presented)
    waits[waitCount++] = {
        .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = m_swapchain.getAcquireSemaphore(),
        .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
    };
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
  // offscreen, the frame timeline's alone
  const VkSubmitInfo2 submit{
      .sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
      .waitSemaphoreInfoCount   = waitCount,
      .pWaitSemaphoreInfos      = waits,
      .commandBufferInfoCount   = 1,
      .pCommandBufferInfos      = &cmdInfo,
      .signalSemaphoreInfoCount = presented ? uint32_t(std::size(signals)) : 1,
      .pSignalSemaphoreInfos    = presented ? signals : &signals[1],
  };
  if(const VkResult r = vkQueueSubmit2(m_device->queue().queue, 1, &submit, VK_NULL_HANDLE); r != VK_SUCCESS)
    return stopped("submitting a frame", r);

  if(presented)
    m_swapchain.presentFrame(m_device->queue().queue);
  m_ring = (m_ring + 1) % uint32_t(m_frames.size());
  return FrameOutcome::Presented;
}

void Viewport::recordPresent(VkCommandBuffer cmd, VkImage picture, VkExtent2D pictureExtent) {
  m_swapchain.cmdTransitionImageForOverwrite(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  // the window's size: a copy that converts the picture's format to the swapchain's; another (a picture of
  // a size of its own), scaled to fit it on a bare window
  const bool     same = sameSize(pictureExtent, m_extent);
  const VkRect2D fit  = same ? VkRect2D{{0, 0}, m_extent} : fitInside(pictureExtent, m_extent);
  if(!same) {
    const VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cmd, m_swapchain.getImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &kLetterbox, 1, &whole);
    nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                           VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
  }
  const VkImageBlit region{
      .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
      .srcOffsets     = {{0, 0, 0}, {int32_t(pictureExtent.width), int32_t(pictureExtent.height), 1}},
      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
      .dstOffsets     = {{fit.offset.x, fit.offset.y, 0},
                         {fit.offset.x + int32_t(fit.extent.width), fit.offset.y + int32_t(fit.extent.height), 1}},
  };
  vkCmdBlitImage(cmd, picture, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_swapchain.getImage(),
                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, same ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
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
