#pragma once

#include "engine/render/develop_pass.hpp"
#include "engine/render/environment.hpp"
#include "engine/render/gpu_scene.hpp"
#include "engine/render/gpu_timer.hpp"
#include "engine/render/path_trace_pass.hpp"
#include "engine/scene/camera.hpp"
#include "engine/scene/math.hpp"
#include "engine/scene/stage.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fv::render {

class Device;
namespace shaderio {
struct PathFrame;  // shaders/shader_io.h, kept out of here with its macros
}

/// What a frame draws, on the render thread only, into a picture of its own that the caller presents
/// or copies: the scene path traced in its surroundings (PathTracePass), or the surroundings alone
/// while there is no scene, as the stage it is given says (the view, the look, the light), developed
/// into the picture (DevelopPass). Each frame adds a sample to the light while the view, the
/// surroundings, the framing, the scene and the size stay as they were, up to kMaxSamples; any change
/// to them starts it over, and the look only develops it again. Owns the scene drawn, the light and
/// the picture, the environment's image and what each frame's passes read; its GPU memory comes from
/// the device's allocator, which the SceneBuilder makes the scenes it is given with.
class Renderer {
public:
  /// The samples of a pixel's light after which a still view stops tracing: the old app's still (its
  /// sample cap, ipc.ts), which a picture without a denoiser still shows a little noise at
  static constexpr uint32_t kMaxSamples = 500;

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
  void setStage(const scene::Stage& stage);
  /// Composes the view for `framing`, drawn as a guide
  void setFraming(const scene::Framing& framing);
  /// Traces a light sample's shadow ray only as often as it can matter (on, the default), or every one:
  /// the same picture, at another cost and grain
  void setShadowRoulette(bool on);
  /// The samples of each pixel's light so far
  uint32_t samples() const { return m_samples; }
  /// How long the GPU took over the path tracer's last sample read back, ms; 0 before one
  double traceMs() const { return m_timer.lastMs(); }

  /// Records the frame, `extent`'s size, into the renderer's picture.
  /// @return the picture, in VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL with its writes visible to
  /// transfers, for the caller to present or copy; null when there is nothing to show (the pass
  /// didn't start, or its image couldn't be made)
  [[nodiscard]] VkImage record(VkCommandBuffer cmd, VkExtent2D extent);

private:
  /// Makes the light and the picture `extent`'s size, when they aren't
  bool ensureImages(VkExtent2D extent);
  /// Writes what this frame's path tracer reads into m_frameData, after the last frame's has read it
  void writeFrameData(VkCommandBuffer cmd, VkExtent2D extent);
  /// What the path tracer reads this frame
  shaderio::PathFrame pathFrame(VkExtent2D extent) const;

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

  PathTracePass  m_pathTrace;
  GpuTimer       m_timer;  ///< the path tracer's samples
  DevelopPass    m_develop;
  nvvk::Image    m_light;   ///< the scene's light, linear: the mean of m_samples samples, developed into the picture
  nvvk::Image    m_output;  ///< the frame's picture, sRGB-encoded, blitted to the swapchain
  EnvironmentMap m_environment;  ///< the studio's image, which lights the scene and the background reads
  nvvk::Buffer   m_frameData;    ///< this frame's PathFrame, written before each dispatch
  nvvk::AccelerationStructure           m_emptyTlas;           ///< what the path tracer traces while there is no scene
  VkExtent2D                            m_imageExtent{};       ///< m_light's and m_output's
  uint32_t                              m_samples        = 0;  ///< in m_light, since it last started over
  bool                                  m_shadowRoulette = true;
  std::chrono::steady_clock::time_point m_lightStarted;        ///< when the first of them was recorded
  bool                                  m_lightFresh = false;  ///< m_light was just made: nothing in it is kept
  bool                                  m_ready      = false;
};

}  // namespace fv::render
