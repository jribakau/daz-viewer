#pragma once

#include "engine/render/environment.hpp"
#include "engine/render/gpu_scene.hpp"
#include "engine/scene/camera.hpp"
#include "engine/scene/lighting.hpp"
#include "engine/scene/look.hpp"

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
/// surroundings alone while there is no scene. Owns the scene drawn, the pass's pipeline and its
/// picture, and the camera; its GPU memory comes from the device's allocator, which the
/// SceneBuilder makes the scenes it is given with.
class Renderer {
public:
  Renderer()                           = default;
  Renderer(const Renderer&)            = delete;
  Renderer& operator=(const Renderer&) = delete;
  ~Renderer() { deinit(); }

  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(Device& device);
  void                      deinit();

  /// Draws `scene` from the next frame on, in place of the last one, and frames `bounds`, unless a
  /// view was set since the last scene (setView). The next submission waits for `ready` first
  /// (takeSceneWait). The last scene is kept until no frame in flight reads it: frames up to
  /// `lastFrame`, the frame timeline's value last submitted.
  void setScene(std::shared_ptr<GpuScene> scene, const scene::Bounds& bounds, const VkSemaphoreSubmitInfo& ready, uint64_t lastFrame);
  bool hasScene() const { return m_scene && !m_scene->empty(); }
  /// What the next submission must wait for before it reads a scene just set; given once
  std::optional<VkSemaphoreSubmitInfo> takeSceneWait() { return std::exchange(m_sceneWait, std::nullopt); }
  /// Frees the scenes replaced at or before `completedFrame` on the frame timeline; with the device
  /// idle, every replaced one
  void releaseRetired(uint64_t completedFrame);

  scene::OrbitCamera& camera() { return m_camera; }
  /// Frames the scene's bounds, at the next frame if none has been drawn yet (the view's shape
  /// isn't known before). The next scene set is framed too, even after a setView.
  void frameScene();
  /// Stands the camera where `view` says, with its lens; the next scene set keeps it, unless the
  /// scene is framed (frameScene) before it comes
  void setView(const scene::CameraView& view);
  /// Composes the view for a frame of `aspect` (width over height), drawn as a guide; 0 for none
  void setFrameAspect(float aspect);
  /// Develops the picture with `look` from the next frame on
  void               setLook(const scene::Look& look) { m_look = look; }
  const scene::Look& look() const { return m_look; }
  /// Lights the scene and draws its surroundings with `lighting` from the next frame on
  void                   setLighting(const scene::Lighting& lighting) { m_lighting = lighting; }
  const scene::Lighting& lighting() const { return m_lighting; }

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
  scene::OrbitCamera                   m_camera;
  scene::Look                          m_look;
  scene::Lighting                      m_lighting;
  float                                m_viewAspect   = 0.0f;   // the last frame's width over height; 0 before one
  bool                                 m_keepNextView = false;  // a view was set: the next scene isn't framed
  bool                                 m_fitPending   = false;  // framed before a frame gave the view's shape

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
