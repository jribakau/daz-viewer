#pragma once

#include "engine/render/compute_pipeline.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <cstdint>
#include <string>

namespace fv::render {

class Device;

/// Local exposure's grid (shaders/local_exposure.slang, its grid and curve in
/// shaders/local_exposure.h): the frame's light, bloom's glow in it, averaged over cells of the
/// picture by bins of its luminance and blurred, for the develop pass to read each pixel's region's
/// level from and lift its shadows and hold its highlights region by region (DevelopPass). Its buffers
/// are made the first frame it draws at a size, and kept.
class LocalExposurePass {
public:
  /// What a frame's grid is made of: the light as the develop pass takes it, sampled linearly, clamped
  /// to the edge, in VK_IMAGE_LAYOUT_GENERAL
  struct Inputs {
    VkDescriptorImageInfo still;              ///< the accumulation's light
    VkDescriptorImageInfo denoised;           ///< Ray Reconstruction's, the same size
    VkDescriptorImageInfo glow;               ///< bloom's glow (BloomPass::glow), or any image when `bloom` is 0
    VkDescriptorImageInfo star;               ///< and its star, or any image when there is none
    float                 lightShare = 1.0f;  ///< how much of the light is `still`'s, the rest `denoised`'s
    VkExtent2D            extent     = {};    ///< the light's size, ensure()'s
    float                 exposure   = 1.0f;  ///< the tone map's: the stops are counted from mid grey after it
    float                 bloom      = 0.0f;  ///< the share of the light in bloom's glow: 0 none
    float                 bloomStar  = 0.0f;  ///< and the star's of the glow
  };

  LocalExposurePass()                                    = default;
  LocalExposurePass(const LocalExposurePass&)            = delete;
  LocalExposurePass& operator=(const LocalExposurePass&) = delete;
  ~LocalExposurePass() { deinit(); }

  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(Device& device);
  void                      deinit();

  /// Makes the grid for a picture `extent` big when it isn't, once no frame in flight reads the last.
  /// @return false when it couldn't be made (said in the log, and not tried again at that size)
  bool ensure(VkExtent2D extent);
  /// Records the grid of the light and its blur into the regions, at ensure()'s size. The caller makes
  /// the light's and the glow's writes visible to compute shaders and the last frame's reads of the
  /// regions done before it; their writes are visible to compute shaders after it.
  void record(VkCommandBuffer cmd, const Inputs& in) const;

  /// The regions' address (DevelopPush::regions): the grid blurred
  uint64_t regions() const { return m_regions.address; }

private:
  /// Frees the buffers; the caller makes sure no frame in flight reads them
  void release();

  Device*                  m_device = nullptr;
  nvvk::ResourceAllocator* m_alloc  = nullptr;  // the device's
  ComputePipeline          m_splat, m_blur;
  nvvk::Buffer             m_grid;      ///< the splat's: (stops summed, blocks) each cell's bins
  nvvk::Buffer             m_regions;   ///< the grid blurred
  VkExtent2D               m_extent{};  ///< the picture's the grid is for; tried there even when it couldn't be made
};

}  // namespace fv::render
