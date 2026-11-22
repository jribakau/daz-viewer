#pragma once

#include "engine/render/compute_pipeline.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <string>
#include <vector>

namespace fv::render {

class Device;
namespace shaderio {
struct BloomPush;  // shaders/shader_io.h, kept out of here with its macros
}

/// Bloom (shaders/bloom.slang, its kernels in shaders/bloom.h): a lens's glow round bright light, and a
/// star when the aperture has blades, made of the frame's light for the develop pass to move a share of
/// each pixel's light into (DevelopPass). The light, halved again and again into a pyramid of blurred
/// levels, is summed back up into the glow, and the star drawn on the quarter-size level. Its images are
/// made the first frame it draws at a size, and kept.
class BloomPass {
public:
  /// What a frame's glow is made of
  struct Inputs {
    VkDescriptorImageInfo still;                  ///< the accumulation's light, sampled linearly, clamped to the edge
    VkDescriptorImageInfo denoised;               ///< Ray Reconstruction's, the same size and sampler
    float                 lightShare    = 1.0f;   ///< how much of the light is `still`'s, the rest `denoised`'s
    VkExtent2D            extent        = {};     ///< the light's size, ensure()'s
    float                 exposure      = 1.0f;   ///< the tone map's: the glow is held in units of its white
    bool                  star          = false;  ///< draw the star
    int                   blades        = 0;      ///< the aperture's: the star's spikes cross its edges
    float                 bladeRotation = 0.0f;   ///< its first corner, radians from the picture's right toward its top
  };

  BloomPass()                            = default;
  BloomPass(const BloomPass&)            = delete;
  BloomPass& operator=(const BloomPass&) = delete;
  ~BloomPass() { deinit(); }

  /// @param sampler what its levels are read with: linear, clamped to the edge
  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(Device& device, VkSampler sampler);
  void                      deinit();

  /// Makes the pyramid and the star for a picture `extent` big when they aren't, once no frame in
  /// flight reads the last, and readies them in `cmd`.
  /// @return false when the picture is too small to bloom or its images couldn't be made (said in the
  /// log, and not tried again at that size)
  bool ensure(VkCommandBuffer cmd, VkExtent2D extent);
  /// What ensure() makes of images for a picture `extent` big, bytes: its levels and its star; none for
  /// one too small to bloom
  static uint64_t imageBytes(VkExtent2D extent);
  /// Records the pyramid, the glow and the star from the light, at ensure()'s size. The caller makes
  /// the light's writes visible to compute shaders and the last frame's reads of the glow done before
  /// it; their writes are visible to compute shaders after it.
  void record(VkCommandBuffer cmd, const Inputs& in) const;

  /// The glow, on the pyramid's first level (half the picture's size), as the develop pass samples it
  VkDescriptorImageInfo glow() const { return sampled(m_levels.front().up); }
  /// The star, on its level (shaderio::kBloomStarLevel)
  VkDescriptorImageInfo star() const { return sampled(m_star); }

private:
  /// A level of the pyramid: the finer one blurred and halved, and its glow (it and the coarser glow)
  struct Level {
    nvvk::Image down, up;
  };

  /// Frees the images; the caller makes sure no frame in flight reads them
  void                  release();
  VkDescriptorImageInfo sampled(const nvvk::Image& image) const;
  void                  dispatch(VkCommandBuffer              cmd,
                                 const ComputePipeline&       pipeline,
                                 const shaderio::BloomPush&   push,
                                 const VkDescriptorImageInfo& a,
                                 const VkDescriptorImageInfo& b,
                                 const nvvk::Image&           out) const;

  Device*                  m_device  = nullptr;
  nvvk::ResourceAllocator* m_alloc   = nullptr;  // the device's
  VkSampler                m_sampler = VK_NULL_HANDLE;
  ComputePipeline          m_down, m_up, m_starLines;
  std::vector<Level>       m_levels;    ///< half, quarter, ...: shaderio::bloomLevels' for m_extent
  nvvk::Image              m_star;      ///< the quarter-size level's
  VkExtent2D               m_extent{};  ///< the picture's the images are for; tried there even when none could be made
};

}  // namespace fv::render
