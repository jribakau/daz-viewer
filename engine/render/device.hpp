#pragma once

#include "engine/render/memory_budget.hpp"

#include <nvvk/context.hpp>
#include <nvvk/resource_allocator.hpp>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace fv::render {

/// The Vulkan instance and device the engine renders with: Vulkan 1.4, every feature the GPU offers,
/// and what presenting to a window needs, and the GPU memory allocator everything is made with. One
/// per process, made on the UI thread before any viewport starts, and released after the last one
/// stops.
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
  [[nodiscard]] std::string init(const Options& options);
  /// Everything made with allocator() must be freed first
  void deinit();

  const nvvk::Context& context() const { return m_context; }
  /// The render thread's queue: frames and presents
  const nvvk::QueueInfo& queue() const { return m_context.getQueueInfo(0); }
  /// The queue scenes are built on from the loader thread, so a build runs beside the frames: a second
  /// queue of queue()'s family, so what it builds needs no ownership transfer. Null when the GPU has
  /// no second queue there; builds then go to queue(), on the render thread.
  const nvvk::QueueInfo* uploadQueue() const { return m_uploadQueue; }
  /// Held while submitting to uploadQueue(), and around anything that needs every queue to itself:
  /// vkDeviceWaitIdle (waitIdle), which a swapchain rebuild calls too
  std::mutex& queueLock() const { return m_queueLock; }
  /// Waits until every queue's work is done, holding queueLock()
  VkResult waitIdle() const;
  /// The GPU memory allocator (VMA's, which any thread may use) every renderer and builder makes its
  /// buffers and images with, so what one makes another can draw or free
  nvvk::ResourceAllocator& allocator() { return m_alloc; }
  /// The memory a scene is put in (budgetHeaps: a discrete GPU's own, an integrated one's every heap) as
  /// the OS shares it out now: what this process may use of it and uses, other programs' use taken out
  /// (VK_EXT_memory_budget; VMA's guess on a driver without it), and the room VMA holds in it. Any thread.
  MemoryBudget memoryBudget() const;
  /// The GPU's name, as the driver gives it
  const std::string& gpuName() const { return m_gpuName; }
  /// Whether shaders may read the device's clock (VK_KHR_shader_clock's shaderDeviceClock): Display › Time's
  bool shaderClock() const { return m_shaderClock; }
  /// Whether a swapchain may be made in an HDR colour space (VK_EXT_swapchain_colorspace)
  bool hdrColorSpaces() const { return m_hdrColorSpaces; }

private:
  // the instance extensions NGX asked for, which the context points into while it lives
  std::vector<std::string>      m_rrInstanceExtensions;
  nvvk::Context                 m_context;
  nvvk::ResourceAllocator       m_alloc;
  const nvvk::QueueInfo*        m_uploadQueue = nullptr;
  mutable std::mutex            m_queueLock;
  std::string                   m_gpuName;
  uint32_t                      m_budgetHeaps    = 0;      // the heaps a scene is put in, a mask (budgetHeaps)
  uint64_t                      m_budgetHeapSize = 0;      // their size, bytes
  bool                          m_budgetFromOs   = false;  // VK_EXT_memory_budget is on: VMA reports the OS's numbers
  bool                          m_shaderClock    = false;  // shaderClock()
  bool                          m_hdrColorSpaces = false;  // hdrColorSpaces()
  mutable std::atomic<uint32_t> m_budgetLooks{0};          // memoryBudget()'s calls, VMA's frame index
  bool                          m_ready = false;
};

}  // namespace fv::render
