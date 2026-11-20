#pragma once

#include "engine/render/gpu_scene.hpp"
#include "engine/scene/camera.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>
#include <nvvk/staging.hpp>

#include <string>

namespace nvvk {
class Swapchain;
}

namespace fv::render {

class Device;

/// What a frame draws, on the render thread only: the scene's first hits shaded flat (the first-hit
/// pass), or the test pattern while there is no scene. Owns the GPU memory allocator, the scene on the
/// GPU, the pass's pipeline and its output image, and the camera.
class Renderer
{
public:
  Renderer() = default;
  Renderer(const Renderer&)            = delete;
  Renderer& operator=(const Renderer&) = delete;
  ~Renderer() { deinit(); }

  /// @return what went wrong, for the user; empty on success
  std::string init(Device& device);
  void        deinit();

  /// Puts `scene` on the GPU in place of the last one and frames it; waits for the GPU.
  /// @return what went wrong; empty on success, and the last scene stays on a failure
  std::string setScene(const scene::Scene& scene);
  bool        hasScene() const { return !m_scene.empty(); }
  const GpuScene::Stats& sceneStats() const { return m_scene.stats(); }

  scene::OrbitCamera& camera() { return m_camera; }
  /// Frames the scene's bounds
  void frameScene();

  /// Records the frame into the swapchain's acquired image and leaves it ready to present.
  void record(VkCommandBuffer cmd, nvvk::Swapchain& swapchain, VkExtent2D extent, double timeSeconds);

private:
  void recordTestPattern(VkCommandBuffer cmd, nvvk::Swapchain& swapchain, VkExtent2D extent, double timeSeconds);
  void recordFirstHit(VkCommandBuffer cmd, nvvk::Swapchain& swapchain, VkExtent2D extent);
  bool ensureOutput(VkExtent2D extent);

  Device*                 m_device = nullptr;
  nvvk::ResourceAllocator m_alloc;
  nvvk::StagingUploader   m_uploader;
  VkCommandPool           m_pool = VK_NULL_HANDLE;  // one-off commands: uploads and builds
  GpuScene                m_scene;
  scene::Bounds           m_sceneBounds;
  scene::OrbitCamera      m_camera;

  VkDescriptorSetLayout m_setLayout      = VK_NULL_HANDLE;
  VkPipelineLayout      m_pipelineLayout = VK_NULL_HANDLE;
  VkPipeline            m_pipeline       = VK_NULL_HANDLE;
  nvvk::Image           m_output;  // the pass's linear colour, blitted to the swapchain
  VkExtent2D            m_outputExtent{};
  bool                  m_ready = false;
};

}  // namespace fv::render
