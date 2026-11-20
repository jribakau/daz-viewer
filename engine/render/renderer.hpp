#pragma once

#include "engine/render/gpu_scene.hpp"
#include "engine/scene/camera.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace nvvk {
class Swapchain;
}

namespace fv::render {

class Device;

/// What a frame draws, on the render thread only: the scene's first hits shaded flat (the first-hit
/// pass), or the test pattern while there is no scene. Owns the GPU memory allocator (shared with the
/// SceneBuilder, which makes the scenes it is given), the scene drawn, the pass's pipeline and its
/// output image, and the camera.
class Renderer {
public:
  Renderer()                           = default;
  Renderer(const Renderer&)            = delete;
  Renderer& operator=(const Renderer&) = delete;
  ~Renderer() { deinit(); }

  /// @return what went wrong, for the user; empty on success
  std::string init(Device& device);
  void        deinit();

  nvvk::ResourceAllocator& allocator() { return m_alloc; }

  /// Draws `scene` from the next frame on, in place of the last one, and frames `bounds`. The next
  /// submission waits for `ready` first (takeSceneWait). The last scene is kept until no frame in
  /// flight reads it: frames up to `lastFrame`, the frame timeline's value last submitted.
  void setScene(std::shared_ptr<GpuScene> scene, const scene::Bounds& bounds, const VkSemaphoreSubmitInfo& ready, uint64_t lastFrame);
  bool hasScene() const { return m_scene && !m_scene->empty(); }
  /// What the next submission must wait for before it reads a scene just set; given once
  std::optional<VkSemaphoreSubmitInfo> takeSceneWait() { return std::exchange(m_sceneWait, std::nullopt); }
  /// Frees the scenes replaced at or before `completedFrame` on the frame timeline; with the device
  /// idle, every replaced one
  void releaseRetired(uint64_t completedFrame);

  scene::OrbitCamera& camera() { return m_camera; }
  /// Frames the scene's bounds
  void frameScene();

  /// Records the frame into the swapchain's acquired image and leaves it ready to present.
  void record(VkCommandBuffer cmd, nvvk::Swapchain& swapchain, VkExtent2D extent, double timeSeconds);

private:
  void recordTestPattern(VkCommandBuffer cmd, nvvk::Swapchain& swapchain, VkExtent2D extent, double timeSeconds);
  void recordFirstHit(VkCommandBuffer cmd, nvvk::Swapchain& swapchain, VkExtent2D extent);
  bool ensureOutput(VkExtent2D extent);

  // A scene replaced while frames up to `lastFrame` may still read it
  struct Retired {
    std::shared_ptr<GpuScene> scene;
    uint64_t                  lastFrame = 0;
  };

  Device*                              m_device = nullptr;
  nvvk::ResourceAllocator              m_alloc;
  std::shared_ptr<GpuScene>            m_scene;
  std::optional<VkSemaphoreSubmitInfo> m_sceneWait;
  std::vector<Retired>                 m_retired;
  scene::Bounds                        m_sceneBounds;
  scene::OrbitCamera                   m_camera;

  VkDescriptorSetLayout m_setLayout      = VK_NULL_HANDLE;
  VkPipelineLayout      m_pipelineLayout = VK_NULL_HANDLE;
  VkPipeline            m_pipeline       = VK_NULL_HANDLE;
  nvvk::Image           m_output;  // the pass's linear colour, blitted to the swapchain
  VkExtent2D            m_outputExtent{};
  bool                  m_ready = false;
};

}  // namespace fv::render
