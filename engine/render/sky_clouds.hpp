#pragma once

#include "engine/render/compute_pipeline.hpp"
#include "engine/render/shaders/sky/sky_clouds_io.h.slang"  // ::shaderio::SkyCloudsParameters
#include "engine/scene/sky.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <glm/glm.hpp>

#include <array>
#include <string>

namespace fv::render {

/// The cloud image's size (the old renderer's kCloudImageSize): columns round the horizon, 0.09 degrees
/// each; rows from the horizon to the zenith, crowded at the horizon. What the camera sees of the clouds
/// is read from it at this sharpness. A drag's preview bakes a quarter of each way.
inline constexpr VkExtent2D kCloudImageSize{4096, 1024};
inline constexpr VkExtent2D kCloudPreviewSize{1024, 256};

/// Where the weather map and the shape are read for an arrangement (the old renderer's cloudSeedOffsetKm): a
/// stretch of their endless tiling far from the last one's, km
glm::vec2 cloudSeedOffsetKm(uint32_t seed);
/// The bake's parameter block for `clouds`: the tiers' layers and takram's medium, the arrangement's offsets,
/// at the settled quality or a drag's preview's
::shaderio::SkyCloudsParameters cloudBakeParameters(const scene::Clouds& clouds, bool preview);
/// The share of the distant ground the clouds leave sunlit (cloudSunlitAirOfTiers); 1 clear
float cloudSunlitGround(const scene::Clouds& clouds);
/// The top of the highest layer the clouds turn on, km above the surface; 0 with none
float cloudTopKm(const scene::Clouds& clouds);
/// The renderer's cloud kind for a low tier's (its CLOUD_TYPE_*)
int cloudType(scene::Clouds::Kind kind);

/// The physical sky's clouds (the old renderer's SkyClouds, its model takram's, in shaders/sky/sky_clouds*):
/// the noise they are cut from, made once; the cloud image, one bake of the layers as the scene's origin
/// sees them for this sun, which the sky's lighting field composes over the sky and the camera's sky reads;
/// a quarter-size preview for a drag; and their shadow on the land round the scene, which the sun's light
/// samples read where they land. Made the first time a sky has clouds; with none the image holds (0, 0, 0,
/// 1), which composes to the sky as it is, and the shadow 1, the sun everywhere.
class SkyClouds {
public:
  SkyClouds()                            = default;
  SkyClouds(const SkyClouds&)            = delete;
  SkyClouds& operator=(const SkyClouds&) = delete;
  ~SkyClouds() { deinit(); }

  /// Makes the passes' pipelines; `skyLayout` is the sky's set's (set 1 of the bake: the atmosphere's tables)
  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(VkDevice device, nvvk::ResourceAllocator& alloc, VkDescriptorSetLayout skyLayout);
  void                      deinit();
  /// Makes the noise and the images (some 110 MB) and records the noise's making into `cmd`
  /// @return what went wrong; empty on success
  [[nodiscard]] std::string create(VkCommandBuffer cmd);
  bool                      created() const { return m_created; }

  /// Records a bake of `clouds` for the sun toward `sunDirection` (the environment's frame) seen from
  /// `observerKm` up into `cmd`, behind a wait for the frames reading the last: what the clouds leave of the
  /// air's light, their shadow, then the march, into the preview (`preview`) or through the filter into the
  /// cloud image and its mips. `skySet` is the sky's set (its tables). Clouds of none clear the images.
  /// `driftKm` is how far the wind has carried them over the land: the bake is of the clouds there.
  void record(VkCommandBuffer      cmd,
              const scene::Clouds& clouds,
              const glm::vec3&     sunDirection,
              float                observerKm,
              bool                 preview,
              VkDescriptorSet      skySet,
              const glm::vec2&     driftKm = glm::vec2(0.0f));
  /// Whether the preview holds the clouds of the moment (the last bake was a preview)
  bool showingPreview() const { return m_showingPreview; }
  /// Whether the last bake had clouds
  bool baked() const { return m_baked; }

  // what the readers sample (GENERAL): the image (round the horizon), the preview, the shadow and the
  // wider shadow the far air is lit by (clamped)
  const VkDescriptorImageInfo& image() const { return m_image.descriptor; }
  const VkDescriptorImageInfo& preview() const { return m_preview.descriptor; }
  const VkDescriptorImageInfo& shadow() const { return m_shadow.descriptor; }
  const VkDescriptorImageInfo& shafts() const { return m_shafts.descriptor; }
  /// The shares of the air's light the clouds leave, the sun's and the sky's (float2, airMain), which the
  /// lighting field's bake reads
  VkDeviceAddress airAddress() const { return m_air.address; }

private:
  /// The bake's passes, entry points of sky_clouds_bake.slang
  enum Pass : uint32_t { March, Filter, Air, AirShade, Shadow, Shafts, PassCount };
  /// The noise's passes, of sky_clouds_noise.slang
  enum Noise : uint32_t { Shape, Detail, Weather, Turbulence, NoiseCount };
  /// Frees the images, their views and the buffers (what create made, or made of them before it failed)
  void release();

  VkDevice                                m_device = VK_NULL_HANDLE;
  nvvk::ResourceAllocator*                m_alloc  = nullptr;
  std::array<ComputePipeline, PassCount>  m_passes;
  std::array<ComputePipeline, NoiseCount> m_noise;
  VkSampler                               m_repeat = VK_NULL_HANDLE;  ///< the noise's: it tiles every way
  VkSampler m_round = VK_NULL_HANDLE;  ///< the cloud images': round the horizon, clamped at the zenith and the horizon
  VkSampler m_clamp = VK_NULL_HANDLE;  ///< the shadows': clamped at their edges
  bool      m_created        = false;
  bool      m_showingPreview = false;
  bool      m_baked          = false;
  bool      m_clear          = true;  ///< the images hold no clouds, and no bake has run since
  uint32_t  m_imageLevels    = 1;
  nvvk::Image m_shapeNoise, m_detailNoise, m_weatherNoise, m_turbulenceNoise;  // the noise, tiling
  nvvk::Image m_image;                                                         ///< the cloud image, mipmapped
  nvvk::Image m_preview;           ///< a drag's, a quarter of each way, one level
  nvvk::Image m_raw;               ///< the settled march before the filter, the image's size
  nvvk::Image m_shadow, m_shafts;  // their shadow on the land, near and wide
  nvvk::Image m_noDepth;  ///< what the march's depth bindings are given: the depth images serve a camera far off, not here
  // storage views of the first levels of what has mips
  VkImageView  m_shapeLevel = VK_NULL_HANDLE, m_detailLevel = VK_NULL_HANDLE, m_weatherLevel = VK_NULL_HANDLE,
               m_imageLevel = VK_NULL_HANDLE;
  nvvk::Buffer m_parameters;  ///< device-local SkyCloudsParameters, written through the command buffer a bake
  nvvk::Buffer m_air;         ///< device-local float2: the air's shares a bake measures
};

}  // namespace fv::render
