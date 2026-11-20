#pragma once

#include "engine/core/command_queue.hpp"

#include <nvvk/swapchain.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace fv::render {

class Device;

/// Draws into one native window on a render thread of its own, so the UI thread never waits on the
/// GPU or the engine: a shader build, a scene load or a long frame stalls this thread, not the window.
///
/// The UI talks to it only through the calls below, each of which posts a command the render thread
/// runs before its next frame, and reads back stats(). The render thread owns the swapchain, the
/// frame ring and everything recorded into it.
class Viewport
{
public:
  struct Stats
  {
    uint64_t frames  = 0;  ///< frames presented since start()
    double   frameMs = 0;  ///< time between presents, smoothed
    uint32_t width   = 0;  ///< the swapchain's size in pixels; 0 while the window is minimised
    uint32_t height  = 0;
    double   sinceFrameMs = 0;  ///< how long ago the last frame was presented: grows while the render thread is busy
  };

  Viewport() = default;
  Viewport(const Viewport&)            = delete;
  Viewport& operator=(const Viewport&) = delete;
  ~Viewport() { stop(); }

  /// Starts drawing into `hwnd`, a native window the caller keeps alive until stop() returns.
  /// @return what went wrong, for the user; empty on success
  std::string start(Device& device, void* hwnd);
  /// Waits for the render thread to finish its frame, then frees the swapchain and the surface.
  void stop();
  bool running() const { return m_thread.joinable(); }

  /// The window changed size: the swapchain is made again at the next frame.
  void resized();
  /// Present at the display's refresh (true), or as fast as frames are drawn (false).
  void setVsync(bool on);
  /// Blocks the render thread for `duration`, as a long shader build would; the window must stay live.
  void stall(std::chrono::milliseconds duration);

  Stats stats() const;

private:
  struct Frame
  {
    VkCommandPool   pool   = VK_NULL_HANDLE;
    VkCommandBuffer cmd    = VK_NULL_HANDLE;
    uint64_t        signal = 0;  ///< the frame timeline's value this slot signals when its GPU work ends
  };

  void        post(std::function<void()> command);
  void        run(std::stop_token stop);
  VkExtent2D  surfaceExtent() const;
  bool        drawFrame(double timeSeconds);
  std::string createFrames();
  void        destroyFrames();

  Device*                                  m_device  = nullptr;
  VkSurfaceKHR                             m_surface = VK_NULL_HANDLE;
  VkCommandPool                            m_transientPool = VK_NULL_HANDLE;  // the swapchain's layout changes
  nvvk::Swapchain                          m_swapchain;
  VkExtent2D                               m_extent{};
  std::vector<Frame>                       m_frames;
  VkSemaphore                              m_timeline = VK_NULL_HANDLE;  // a frame's GPU work done
  uint32_t                                 m_ring     = 0;
  bool                                     m_vsync    = true;
  bool                                     m_reportedAcquireError = false;
  std::stop_token                          m_stop;
  core::CommandQueue<std::function<void()>> m_commands;
  std::jthread                             m_thread;

  std::atomic<uint64_t> m_statFrames{0};
  std::atomic<double>   m_statFrameMs{0};
  std::atomic<uint32_t> m_statWidth{0};
  std::atomic<uint32_t> m_statHeight{0};
  std::atomic<int64_t>  m_statPresentedNs{0};  // steady clock, when the last frame was presented
};

}  // namespace fv::render
