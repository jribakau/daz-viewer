#pragma once

#include "engine/render/gpu_scene.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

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

  /// Frees the scenes drawn (and those replaced, still in flight), the GPU done with them, and returns
  /// once they are freed: on the render thread's side. False when it couldn't (the viewport stopped).
  using DropDrawn = std::function<bool()>;

  /// Builds `scene` into `into` and waits for the GPU to finish, here and not on the render thread: on
  /// the version it built last (GpuScene::plan's `drawn`), sharing with it what didn't change and making
  /// only the rest. It checks the GPU has the memory for that (GpuScene::need) with kBuildHeadroom and
  /// `framesToCome` to spare beside the scenes held; where it hasn't, the scene is built whole instead:
  /// beside them, or else once `dropDrawn` has freed them, or not at all, and then the build fails rather
  /// than overcommit (BuildRoom); the log says which, with the numbers. A submission on another queue
  /// that reads the result must wait for ready() first: device writes reach another queue only through a
  /// semaphore.
  /// @param framesToCome what the frames may yet make of the GPU's memory while it builds, bytes
  ///                     (Renderer::imagesToCome)
  /// @return what went wrong, for the user; empty on success, and `into` is left empty on a failure
  [[nodiscard]] std::string build(std::shared_ptr<const scene::RenderScene> scene,
                                  const std::shared_ptr<GpuScene>&          into,
                                  const DropDrawn&                          dropDrawn,
                                  uint64_t                                  framesToCome);
  /// Builds the version it built last again into `into`, its BLASes built to be refitted (a drag's)
  /// built anew, compacted, and the rest shared: what it draws the same, traced faster (a polish, once
  /// a drag's edits stop). Only beside the scenes held: without the room it waits for the next edit.
  /// @return whether it made one; `into` is left empty when it didn't
  bool polish(const std::shared_ptr<GpuScene>& into, uint64_t framesToCome);
  /// Whether the version it built last has BLASes a polish would build again
  bool polishable() const { return m_previous && m_previous->polishable(); }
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

  /// Makes room for `into`'s build (planned): as roomForBuild says, with `framesToCome` (build's) spared
  /// past kBuildHeadroom, and `dropDrawn` when the scenes held must go first (none: beside them or not at all).
  /// @return why there is none, for the user; empty when there is
  [[nodiscard]] std::string makeRoom(const GpuScene& into, const DropDrawn& dropDrawn, uint64_t framesToCome);
  /// Puts `into`, planned, on the GPU: creates it, copies its data up and builds it, and keeps it as the
  /// version the next is built on. `started` is when its build began.
  /// @return what went wrong, for the user; empty on success, and `into` is left empty on a failure
  [[nodiscard]] std::string make(std::shared_ptr<const scene::RenderScene> scene,
                                 const std::shared_ptr<GpuScene>&          into,
                                 std::chrono::steady_clock::time_point     started);
  /// What freeing the scenes this builder built, which are held still, would give back of the GPU's
  /// memory, bytes: their own, their textures, the last build's kept for the next (m_textures) and what
  /// the props hidden kept (m_hidden), but for what `into` shares of them
  uint64_t droppableBytes(const GpuScene& into);
  /// Copies `uploads` into their buffers through the staging ring, a submission a slot
  [[nodiscard]] VkResult upload(std::span<const GpuScene::Upload> uploads);
  /// Records with `record` into the build's command buffer, submits it and waits for it to run
  [[nodiscard]] VkResult run(const GpuScene::Record& record);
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
  /// What the props hidden kept (GpuScene::Hidden), held here alone once no version draws it: the next build
  /// shares it where a prop is shown again, and an update that doesn't fit lets it go first
  std::shared_ptr<const GpuScene::Hidden>    m_hidden;
  std::vector<std::weak_ptr<const GpuScene>> m_scenes;  // the scenes it built, for as long as they are held
  // the version it built last and its scene, which the next is built on (and a polish of it built again):
  // let go with the scenes held when a build needs their room
  std::shared_ptr<const GpuScene>           m_previous;
  std::shared_ptr<const scene::RenderScene> m_previousScene;
};

}  // namespace fv::render
