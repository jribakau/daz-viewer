// The viewport's View › Display mode and its HDR display output (viewport.hpp): the swapchain made in
// the format that sends the picture as the settings and the window's display say, and the renderer told.

#include "engine/render/device.hpp"
#include "engine/render/viewport.hpp"

#include <nvutils/logger.hpp>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <mutex>
#include <utility>
#include <vector>

namespace fv::render {

namespace {
// How often the render thread looks at the window's display: HDR turned on or off in Windows, or the
// window moved to another display, shows within this (the old renderer's)
constexpr auto kDisplayCheckEvery = std::chrono::seconds(1);

// What a surface format is called in the log
const char* signalName(std::optional<RenderSettings::HdrSignal> signal) {
  if(!signal)
    return "SDR";
  return *signal == RenderSettings::HdrSignal::Hdr10 ? "HDR10" : "scRGB";
}
}  // namespace

void Viewport::setDisplay(DisplayMode mode) {
  {
    std::lock_guard lock(m_statMutex);
    m_pixelTimes.clear();  // the breakdown starts anew with the mode
  }
  post([this, mode] {
    m_renderer.setDisplay(mode);
    // said at once: a viewport at rest draws no frame until Time's pipeline comes
    m_statDisplay.store(m_renderer.displayDrawn(), std::memory_order_relaxed);
    m_statDisplayNote.store(m_renderer.displayNote(), std::memory_order_relaxed);
  });
}

std::vector<PixelTimeShare> Viewport::pixelTimes() const {
  std::lock_guard lock(m_statMutex);
  return m_pixelTimes;
}

void Viewport::checkDisplay(bool now) {
  const auto at = std::chrono::steady_clock::now();
  if(!now && m_displayAsked != std::chrono::steady_clock::time_point{} && at - m_displayAsked < kDisplayCheckEvery)
    return;
  if(m_frames.empty())
    return;  // the swapchain is made first: the formats it offers are known by then
  const bool first = m_displayAsked == std::chrono::steady_clock::time_point{};
  m_displayAsked   = at;
  m_display        = displayHdrOf(m_window);
  if(first)
    LOGI("Viewport: the window's display is %s, looked at in %.2f ms\n", m_display.hdr ? "in HDR" : "SDR",
         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - at).count());
  const bool hdrDisplay = m_display.hdr && m_device->hdrColorSpaces();
  {
    std::lock_guard lock(m_statMutex);
    m_statHdrDisplay = hdrDisplay;
  }

  // the format the picture is to be sent in, of those the surface offers now; nothing to ask while it is
  // SDR and stays so
  const VkSurfaceFormatKHR current = m_swapchain.getSurfaceFormat().surfaceFormat;
  const bool               hdr     = m_hdrWanted && hdrDisplay && !m_hdrFailed;
  if(!hdr && !hdrSignalOf(current.colorSpace))
    return;
  const VkPhysicalDevice          physical = m_device->context().getPhysicalDevice();
  std::vector<VkSurfaceFormatKHR> offered;
  for(const VkSurfaceFormat2KHR& format : nvvk::Swapchain::getAvailableFormats(physical, m_surface))
    offered.push_back(format.surfaceFormat);
  const std::optional<VkSurfaceFormatKHR> wanted = hdr ? hdrFormatIn(offered, m_hdrSignal) : std::nullopt;
  const VkSurfaceFormatKHR                format = wanted ? *wanted : sdrFormatIn(offered);
  if(format.format == current.format && format.colorSpace == current.colorSpace)
    return;
  const VkSurfaceFormat2KHR preferred{.sType = VK_STRUCTURE_TYPE_SURFACE_FORMAT_2_KHR, .surfaceFormat = format};
  if(m_swapchain.setPreferredSwapchainFormat(preferred))  // made again in it by the next turn
    LOGI("Viewport: the picture is sent in %s from now on (%s, %s)\n", signalName(hdrSignalOf(format.colorSpace)),
         string_VkFormat(format.format), string_VkColorSpaceKHR(format.colorSpace));
  else {
    m_swapchain.requestRebuild();  // the formats it knows are older than the display's: it learns them, then this
    m_displayAsked = {};
  }
}

bool Viewport::setRendererHdr() {
  const std::optional<RenderSettings::HdrSignal> signal = hdrSignalOf(m_swapchain.getSurfaceFormat().surfaceFormat.colorSpace);
  std::optional<HdrOutput> output;
  if(signal)
    output = HdrOutput{.signal = *signal, .levels = hdrLevels(m_display, m_hdrPaperWhite, m_hdrPeak)};
  m_renderer.setHdrOutput(output);
  std::lock_guard lock(m_statMutex);
  return std::exchange(m_statHdr, output) != output;
}

}  // namespace fv::render
