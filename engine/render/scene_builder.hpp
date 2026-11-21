#pragma once

#include "engine/render/gpu_scene.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <array>
#include <span>
#include <string>

namespace nvvk {
struct QueueInfo;
}

namespace fv::render {

class Device;

/// Puts scenes on the GPU without stopping the frames: the geometry goes up through a staging ring of
/// its own and the BLAS builds run on the device's upload queue, from the thread that calls build()
/// (the viewport's build thread). On a GPU without an upload queue they go to the main queue, and build()
/// must then be called on the render thread. One thread at a time calls build().
class SceneBuilder {
public:
  SceneBuilder()                               = default;
  SceneBuilder(const SceneBuilder&)            = delete;
  SceneBuilder& operator=(const SceneBuilder&) = delete;
  ~SceneBuilder() { deinit(); }

  /// Makes the staging ring and the commands, with the device's allocator, which the render thread
  /// draws the scenes with.
  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(Device& device);
  void                      deinit();
  /// Whether build() runs beside the frames (true), or has to be called on the render thread
  bool besideFrames() const;

  /// Builds `scene` into `into` and waits for the GPU to finish, here and not on the render thread.
  /// A submission on another queue that reads the result must wait for ready() first: device writes
  /// reach another queue only through a semaphore.
  /// @return what went wrong, for the user; empty on success, and `into` is left empty on a failure
  [[nodiscard]] std::string build(const scene::RenderScene& scene, GpuScene& into);
  /// What the first submission reading the last build waits for; already signalled once build()
  /// returns, so the wait costs nothing
  VkSemaphoreSubmitInfo ready() const;

private:
  static constexpr size_t kStagingSlots = 2;  // one fills while the other's copy runs

  /// A slot of the staging ring: host memory the CPU fills and a copy reads, reused once that copy
  /// has run
  struct Slot {
    nvvk::Buffer    staging;
    VkCommandBuffer cmd  = VK_NULL_HANDLE;
    uint64_t        done = 0;  ///< the timeline's value its last copy signals
  };

  /// Copies `uploads` into their buffers through the staging ring, a submission a slot
  [[nodiscard]] VkResult upload(std::span<const GpuScene::Upload> uploads);
  /// Submits `cmd` signalling the timeline's next value, and returns that value (0 on a failure)
  uint64_t               submit(VkCommandBuffer cmd);
  [[nodiscard]] VkResult waitFor(uint64_t value) const;

  Device*                         m_device = nullptr;
  const nvvk::QueueInfo*          m_queue  = nullptr;
  nvvk::ResourceAllocator*        m_alloc  = nullptr;
  std::array<Slot, kStagingSlots> m_slots;
  size_t                          m_nextSlot  = 0;
  VkCommandPool                   m_pool      = VK_NULL_HANDLE;
  VkCommandBuffer                 m_buildCmd  = VK_NULL_HANDLE;
  VkSemaphore                     m_timeline  = VK_NULL_HANDLE;  // counts this builder's submissions done
  uint64_t                        m_submitted = 0;
  uint64_t                        m_built     = 0;       // the value the last finished build signalled
  std::shared_ptr<const GpuScene::Textures> m_textures;  // the last build's, which the next takes if they hold its images
};

}  // namespace fv::render
