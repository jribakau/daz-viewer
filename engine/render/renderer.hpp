#pragma once

#include "engine/render/environment.hpp"
#include "engine/render/gpu_scene.hpp"
#include "engine/scene/camera.hpp"
#include "engine/scene/math.hpp"
#include "engine/scene/stage.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fv::render {

class Device;
namespace shaderio {
struct FirstHitFrame;  // shaders/first_hit_io.h, kept out of here with its macros
}

/// What a frame draws, on the render thread only, into a picture of its own that the caller presents
/// or copies: the scene's first hits shaded flat in its surroundings (the first-hit pass), or the
/// surroundings alone while there is no scene, as the stage it is given says (the view, the look,
/// the light). Owns the scene drawn, and the pass's pipeline and picture; its GPU memory comes from
/// the device's allocator, which the SceneBuilder makes the scenes it is given with.
class Renderer {
public:
  Renderer()                           = default;
  Renderer(const Renderer&)            = delete;
  Renderer& operator=(const Renderer&) = delete;
  ~Renderer() { deinit(); }

  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(Device& device);
  void                      deinit();

  /// Draws `scene` from the next frame on, in place of the last one, its ground under `bounds`. The
  /// next submission waits for `ready` first (takeSceneWait). The last scene is kept until no frame in
  /// flight reads it: frames up to `lastFrame`, the frame timeline's value last submitted.
  void setScene(std::shared_ptr<GpuScene> scene, const scene::Bounds& bounds, const VkSemaphoreSubmitInfo& ready, uint64_t lastFrame);
  bool hasScene() const { return m_scene && !m_scene->empty(); }
  /// What the next submission must wait for before it reads a scene just set; given once
  std::optional<VkSemaphoreSubmitInfo> takeSceneWait() { return std::exchange(m_sceneWait, std::nullopt); }
  /// Frees the scenes replaced at or before `completedFrame` on the frame timeline; with the device
  /// idle, every replaced one
  void releaseRetired(uint64_t completedFrame);

  /// Draws with `stage` from the next frame on: its view, look and light
  void setStage(const scene::Stage& stage) { m_stage = stage; }
  /// Composes the view for `framing`, drawn as a guide
  void setFraming(const scene::Framing& framing) { m_framing = framing; }

  /// Records the frame, `extent`'s size, into the renderer's picture.
  /// @return the picture, in VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL with its writes visible to
  /// transfers, for the caller to present or copy; null when there is nothing to show (the pass
  /// didn't start, or its image couldn't be made)
  [[nodiscard]] VkImage record(VkCommandBuffer cmd, VkExtent2D extent);

private:
  void recordFirstHit(VkCommandBuffer cmd, VkExtent2D extent);
  bool ensureOutput(VkExtent2D extent);
  /// What the first-hit pass reads this frame
  shaderio::FirstHitFrame firstHitFrame(VkExtent2D extent) const;

  // A scene replaced while frames up to `lastFrame` may still read it
  struct Retired {
    std::shared_ptr<GpuScene> scene;
    uint64_t                  lastFrame = 0;
  };

  Device*                              m_device = nullptr;
  nvvk::ResourceAllocator*             m_alloc  = nullptr;  // the device's
  std::shared_ptr<GpuScene>            m_scene;
  std::optional<VkSemaphoreSubmitInfo> m_sceneWait;
  std::vector<Retired>                 m_retired;
  scene::Bounds                        m_sceneBounds;
  scene::Stage                         m_stage;
  scene::Framing                       m_framing;
  float                                m_viewAspect = 0.0f;  // this frame's width over height

  VkDescriptorSetLayout       m_setLayout      = VK_NULL_HANDLE;
  VkPipelineLayout            m_pipelineLayout = VK_NULL_HANDLE;
  VkPipeline                  m_pipeline       = VK_NULL_HANDLE;
  nvvk::Image                 m_output;       ///< the pass's picture, sRGB-encoded, blitted to the swapchain
  EnvironmentMap              m_environment;  ///< the studio's image, which the background reads
  nvvk::Buffer                m_frameData;    ///< this frame's FirstHitFrame, written before each dispatch
  nvvk::AccelerationStructure m_emptyTlas;    ///< what the pass traces while there is no scene
  VkExtent2D                  m_outputExtent{};
  bool                        m_ready = false;
};

}  // namespace fv::render
