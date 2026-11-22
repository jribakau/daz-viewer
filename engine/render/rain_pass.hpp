#pragma once

#include "engine/render/compute_pipeline.hpp"
#include "engine/render/shaders/rain_io.h"
#include "engine/render/weather.hpp"
#include "engine/scene/camera.hpp"
#include "engine/scene/surroundings.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <chrono>
#include <cstdint>
#include <string>

namespace fv::render {

class Device;

/// The rain in the air (the old renderer's Rain, shaders/rain.slang): at a rate in mm/h, Marshall and
/// Palmer's sizes falling at their own speeds, slanted by the wind, each drawn as the streak its fall makes
/// over the camera's shutter, lit by the environment round it and the sun behind it, over the light the
/// develop pass takes: after the denoisers, so a still keeps them sharp and the moving view doesn't smear
/// them, before bloom and the tone map.
///
/// Each frame it rains it traces a shelter map from above (none falls under a roof, a tree or a figure),
/// which the path tracer reads too for where it rains on what (PathWeather), and hides a drop behind the
/// scene by a depth pass of its own. Drops from kMinDistance to kReach metres out are drawn; past that their
/// streaks are under a pixel, the air's haze. While they fall its clock runs, and the viewport keeps drawing.
/// On the render thread only.
class RainPass {
public:
  /// The cells round the eye drops are drawn from: a metre across, at most this many a frame, at most this
  /// many drops each (the old renderer's)
  static constexpr float    kCellSize  = 1.0f;
  static constexpr size_t   kMostCells = 16384;
  static constexpr uint32_t kMostSlots = 4096;
  /// Nearer drops are out of focus and would fill the frame, metres; and how far out drops are drawn
  static constexpr float kMinDistance = 0.3f;
  static constexpr float kReach       = 15.0f;
  /// The longest frame's fall counted, seconds: a stall counts as a short frame
  static constexpr float kLongestFrame = 0.1f;
  /// The clock goes round, so a float holds it finely, seconds
  static constexpr float kClockWrap = 600.0f;
  /// A fainter drop is drawn at a chance of its coverage over this (rainEmit)
  static constexpr float kMinCoverage = 0.04f;
  /// How far out splashes are drawn, metres, and a splash cell's slots at most
  static constexpr float    kSplashReach     = 8.0f;
  static constexpr uint32_t kMostSplashSlots = 64;
  /// How high over the eye the shelter map's rays start, metres
  static constexpr float kShelterAbove = 200.0f;

  RainPass()                           = default;
  RainPass(const RainPass&)            = delete;
  RainPass& operator=(const RainPass&) = delete;
  ~RainPass() { deinit(); }

  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(Device& device);
  void                      deinit();

  /// Whether it rains: the frame prepares and composes it
  bool active() const { return m_rate > 0.0f; }
  /// Whether its drops fall: every frame draws them anew
  bool falling() const { return active() && m_falling; }
  /// What it makes at the light's size `extent` while it rains, bytes: its overlay, the light with it over it,
  /// the depth, and the streaks drawn (a picture of a size of its own counts them: Renderer::pictureBytes)
  static uint64_t imageBytes(VkExtent2D extent);

  /// What a frame prepares the rain by
  struct Frame {
    const scene::Surroundings* surroundings = nullptr;
    scene::RayFrame            ray;                            ///< the camera's, for the light's size
    VkExtent2D                 extent{};                       ///< the light's
    VkAccelerationStructureKHR tlas         = VK_NULL_HANDLE;  ///< the scene's, or an empty one
    bool                       hasScene     = false;           ///< there is a scene to shelter under
    float                      groundHeight = 0.0f;   ///< where drops land that nothing stops (the floor, its water)
    bool                       ground       = false;  ///< whether there is a ground
    std::chrono::steady_clock::time_point now;
  };
  /// Before the path tracer, every frame: the clock moved on, the frame planned (the cells the camera sees)
  /// and the shelter map traced, which the path tracer reads for where it rains on what
  /// @return the rain as the path tracer's weather reads it; none while it doesn't rain
  RainNow prepare(VkCommandBuffer cmd, const Frame& frame);

  /// What composing the rain over the light reads
  struct Compose {
    VkImageView           light      = VK_NULL_HANDLE;  ///< the still's, RGBA32F, in VK_IMAGE_LAYOUT_GENERAL
    VkImageView           denoised   = VK_NULL_HANDLE;  ///< Ray Reconstruction's, in VK_IMAGE_LAYOUT_GENERAL
    float                 lightShare = 1.0f;            ///< how much of the light is `light`'s
    VkDescriptorImageInfo environment{};                ///< what lights the scene round it (the path tracer's)
    VkDescriptorSet       textures = VK_NULL_HANDLE;    ///< the scene's (its cut-outs); none: no scene
    VkDeviceAddress       parts = 0, materials = 0;     ///< the scene's tables; none: no scene
    VkDeviceAddress       pathFrame  = 0;               ///< this frame's PathFrame, the environment and the sun's
    float                 lightScale = 1.0f;            ///< PathFrame::lightScale
    /// The frame goes on with the still the frames before drew (nothing the camera sees changed since): the
    /// depth they traced holds, and isn't traced again
    bool sameView = false;
  };
  /// After the light is traced, before it is developed: the drops drawn over it, prepare()'s; the depth of what
  /// the camera sees traced first where it doesn't hold (Compose::sameView), a band of rows a dispatch
  /// @return the light with the rain over it, the light's size, RGBA32F in VK_IMAGE_LAYOUT_GENERAL, its writes
  ///         visible to compute shaders and transfers; null where it doesn't rain this frame (or its images
  ///         couldn't be made)
  VkImageView compose(VkCommandBuffer cmd, const Compose& in);
  /// The image compose() last returned, for a capture to copy
  const nvvk::Image& composed() const { return m_composite; }

private:
  /// Makes the images and the buffers that hang on the light's size, when they aren't
  bool                      ensureImages(VkExtent2D extent);
  void                      releaseImages();
  [[nodiscard]] std::string makeDrawPipeline();

  Device*                  m_device = nullptr;
  nvvk::ResourceAllocator* m_alloc  = nullptr;
  // the passes: rain.slang's entry points
  ComputePipeline       m_shelter, m_depth, m_light, m_cull, m_splash, m_compose;
  VkDescriptorSetLayout m_textureLayout = VK_NULL_HANDLE;  // set 1 of the depth pass, the scene's textures'
  VkDescriptorPool      m_noTexturePool = VK_NULL_HANDLE;
  VkDescriptorSet       m_noTextures    = VK_NULL_HANDLE;  // bound where there is no scene
  VkPipelineLayout      m_drawLayout    = VK_NULL_HANDLE;
  VkPipeline            m_draw          = VK_NULL_HANDLE;  // the streaks over the overlay
  // the frame's RainFrame and its cells; the light table, the shelter map, the drops drawn and their draw
  nvvk::Buffer m_frame, m_cells, m_lightTable, m_shelterMap, m_streaks, m_drawArgs;
  // at the light's size: the depth, the overlay the drops are drawn into, and the light with them over it
  nvvk::Buffer m_depthBuffer;
  nvvk::Image  m_overlay, m_composite;
  VkExtent2D   m_imageExtent{};
  bool         m_imagesFresh = false;  // just made: taken out of VK_IMAGE_LAYOUT_UNDEFINED first
  // the depth holds what the camera sees in the still going on, traced over this TLAS
  bool                       m_depthKept = false;
  VkAccelerationStructureKHR m_depthTlas = VK_NULL_HANDLE;
  uint32_t                   m_framesOff = 0;  // the frames prepared since it last rained

  // this frame's plan (prepare)
  shaderio::RainFrame                   m_rf{};
  VkExtent2D                            m_extent{};
  VkAccelerationStructureKHR            m_tlas        = VK_NULL_HANDLE;
  float                                 m_rate        = 0.0f;
  bool                                  m_falling     = true;
  float                                 m_time        = 0.0f;
  bool                                  m_prepared    = false;
  uint32_t                              m_slots       = 0;
  uint32_t                              m_cellCount   = 0;
  uint32_t                              m_splashSlots = 0;
  std::chrono::steady_clock::time_point m_lastFrame;
};

}  // namespace fv::render
