#pragma once

#include "engine/render/gpu_scene.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/staging.hpp>

#include <string>

namespace nvvk {
struct QueueInfo;
}

namespace fv::render {

class Device;

/// Puts scenes on the GPU without stopping the frames: the upload and the BLAS builds go to the
/// device's upload queue, with a command pool and staging of their own, from the thread that calls
/// build() (the viewport's loader). On a GPU without an upload queue they go to the main queue, and
/// build() must then be called on the render thread. One thread at a time calls build().
class SceneBuilder {
public:
  SceneBuilder()                               = default;
  SceneBuilder(const SceneBuilder&)            = delete;
  SceneBuilder& operator=(const SceneBuilder&) = delete;
  ~SceneBuilder() { deinit(); }

  /// `alloc` is shared with the render thread (VMA is thread-safe) and must outlive this builder.
  /// @return what went wrong, for the user; empty on success
  std::string init(Device& device, nvvk::ResourceAllocator& alloc);
  void        deinit();
  /// Whether build() runs beside the frames (true), or has to be called on the render thread
  bool besideFrames() const;

  /// Builds `scene` into `into` and waits for the GPU to finish, here and not on the render thread.
  /// A submission on another queue that reads the result must wait for ready() first: device writes
  /// reach another queue only through a semaphore.
  /// @return what went wrong, for the user; empty on success, and `into` is left empty on a failure
  std::string build(const scene::Scene& scene, GpuScene& into);
  /// What the first submission reading the last build waits for; already signalled once build()
  /// returns, so the wait costs nothing
  VkSemaphoreSubmitInfo ready() const;

private:
  Device*                  m_device = nullptr;
  const nvvk::QueueInfo*   m_queue  = nullptr;
  nvvk::ResourceAllocator* m_alloc  = nullptr;
  nvvk::StagingUploader    m_staging;
  VkCommandPool            m_pool     = VK_NULL_HANDLE;
  VkCommandBuffer          m_cmd      = VK_NULL_HANDLE;
  VkSemaphore              m_timeline = VK_NULL_HANDLE;  // counts the builds finished
  uint64_t                 m_built    = 0;
};

}  // namespace fv::render
