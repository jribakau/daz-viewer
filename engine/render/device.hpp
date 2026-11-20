#pragma once

#include <nvvk/context.hpp>

#include <mutex>
#include <string>

namespace fv::render {

/// The Vulkan instance and device the engine renders with: Vulkan 1.4, every feature the GPU offers,
/// and what presenting to a window needs. One per process, made on the UI thread before any viewport
/// starts, and released after the last one stops.
class Device {
public:
  struct Options {
    bool validation = false;  ///< the Khronos validation layer, its messages to the log
  };

  Device()                         = default;
  Device(const Device&)            = delete;
  Device& operator=(const Device&) = delete;
  ~Device() { deinit(); }

  /// @return what went wrong, for the user; empty on success
  std::string init(const Options& options);
  void        deinit();

  const nvvk::Context& context() const { return m_context; }
  /// The render thread's queue: frames and presents
  const nvvk::QueueInfo& queue() const { return m_context.getQueueInfo(0); }
  /// The queue scenes are built on from the loader thread, so a build runs beside the frames: a second
  /// queue of queue()'s family, so what it builds needs no ownership transfer. Null when the GPU has
  /// no second queue there; builds then go to queue(), on the render thread.
  const nvvk::QueueInfo* uploadQueue() const { return m_uploadQueue; }
  /// Held while submitting to uploadQueue(), and around anything that needs every queue to itself:
  /// vkDeviceWaitIdle, which a swapchain rebuild calls too
  std::mutex& queueLock() const { return m_queueLock; }
  /// The GPU's name, as the driver gives it
  const std::string& gpuName() const { return m_gpuName; }

private:
  nvvk::Context          m_context;
  const nvvk::QueueInfo* m_uploadQueue = nullptr;
  mutable std::mutex     m_queueLock;
  std::string            m_gpuName;
  bool                   m_ready = false;
};

}  // namespace fv::render
