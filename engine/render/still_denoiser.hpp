#pragma once

#include "engine/render/compute_pipeline.hpp"
#include "engine/render/gpu_timer.hpp"
#include "engine/render/ray_reconstruction.hpp"
#include "engine/render/still_schedule.hpp"

#include <glm/glm.hpp>
#include <nvvk/resources.hpp>

#include <cstdint>
#include <string>

namespace nvvk {
class ResourceAllocator;
}

namespace fv::render {

class Device;

/// DLSS Ray Reconstruction as the still's denoiser (the old renderer's RrStillDenoiser): the still's
/// light through a network of its own at its own size (DLAA), its history reset, at the checkpoints of
/// its schedule (StillSchedule) and on its final image. Its guides are the moving view's, averaged over
/// the still's samples as its light is (path_trace_still.slang); its motion is zero, as nothing moved.
/// After each denoise, a pixel whose samples have settled takes back its own light (Keep detail,
/// still_keep.h). The guides have a sample count of their own (the old renderer's GuideAccumulation):
/// they begin when the denoiser comes up, and the light it denoises goes on. Its images and network
/// exist only while it is used.
class StillDenoiser {
public:
  /// The samples by which the picture has blended from the moving view's last frame into the denoised
  /// still (the old app's HANDOFF_SPP), which the still's first denoises come sooner for, at each
  /// doubling of its samples from 4, and at this. Every still is scheduled so: one that began without
  /// the moving view's frames (the app's start, the denoiser turned on) would otherwise be denoised at
  /// each multiple of the interval, 62 times in 500 samples.
  static constexpr uint32_t kHandoffSamples = 32;

  /// The guides the path tracer averages into (PathTracePass::Variant::StillGuides)
  struct Guides {
    VkImageView diffuseAlbedo   = VK_NULL_HANDLE;
    VkImageView specularAlbedo  = VK_NULL_HANDLE;
    VkImageView normalRoughness = VK_NULL_HANDLE;
    VkImageView moments         = VK_NULL_HANDLE;
    VkImageView depth           = VK_NULL_HANDLE;
  };
  /// The still a denoise reads
  struct Still {
    RayReconstruction::Image light;              ///< its light, the samples' mean (RGBA32F), in VK_IMAGE_LAYOUT_GENERAL
    uint32_t                 samples       = 0;  ///< in it
    uint32_t                 guideSamples  = 0;  ///< in its guides: as many, or fewer when they began after it
    uint32_t                 maxSamples    = 0;  ///< it stops at: its image there is the final one
    glm::mat4                worldToView   = glm::mat4(1.0f);  ///< the camera's (RayReconstruction::Frame)
    glm::mat4                viewToClip    = glm::mat4(1.0f);
    float                    keepThreshold = 0.0f;  ///< Keep detail's, in the scene's light (stillKeepThreshold)
  };

  /// Makes the Keep pass and the timer; any thread, before a frame uses it.
  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(Device& device);
  void                      deinit();

  /// Makes the images and the network for `extent`, when they aren't, recorded into `cmd`; waits for
  /// the queue when it replaces them. False when it can't: said in the log, and not tried again at
  /// that size until retry() (what it holds there freed).
  bool ensure(VkCommandBuffer cmd, RayReconstruction& rr, VkExtent2D extent);
  /// Frees the images and the network; the caller has waited for the frames in flight
  void release(RayReconstruction& rr);
  /// Whether ensure() has made the images for `extent`
  bool madeAt(VkExtent2D extent) const;
  /// What ensure() makes of images for `extent`, bytes (imageBytes); its network's aren't known
  static uint64_t imageBytes(VkExtent2D extent);
  /// What failed is tried again
  void retry() { m_failedAt = {}; }

  /// The images the path tracer averages the guides into, as ensure() made them
  Guides guides() const;
  /// A new still: nothing of it denoised yet
  void restart();
  /// After a sample of `still`: denoises it, recorded into `cmd`, when its schedule says, or again when
  /// Keep detail's threshold moved (the look's exposure did).
  /// @return false when the network failed (said in the log): the still is shown as it is
  bool update(VkCommandBuffer cmd, RayReconstruction& rr, const Still& still);
  /// Reads back the GPU's times of the denoises done
  void poll() { m_timer.poll(); }

  /// The samples of the still's light the image in output() was denoised from; 0 when none is of this still
  uint32_t denoisedSamples() const { return m_denoised; }
  /// The denoised still, RGBA32F, in VK_IMAGE_LAYOUT_GENERAL
  VkImageView output() const { return m_output.descriptor.imageView; }
  /// The image output() is a view of, for a capture to copy (CaptureReadback)
  const nvvk::Image& outputImage() const { return m_output; }
  /// The denoises of this still recorded
  uint32_t count() const { return m_count; }
  /// Their mean GPU time over those read back, ms; 0 before one, or on a queue that keeps no time
  double meanMs() const { return m_timer.count() > 0 ? m_timer.totalMs() / m_timer.count() : 0.0; }

private:
  /// Frees the images; the caller has waited for the frames in flight
  void destroyImages();

  Device*                  m_device = nullptr;
  nvvk::ResourceAllocator* m_alloc  = nullptr;
  ComputePipeline          m_keep;   ///< still_keep.slang
  GpuTimer                 m_timer;  ///< the denoises, the Keep pass with them
  nvvk::Image   m_diffuseAlbedo, m_specularAlbedo, m_normalRoughness, m_moments, m_depth;  ///< the guides' means
  nvvk::Image   m_motion;                                                                  ///< zero, cleared once
  nvvk::Image   m_output;                                                                  ///< the denoised still
  VkExtent2D    m_extent{};
  VkExtent2D    m_failedAt{};  ///< the size it last failed at
  StillSchedule m_schedule;
  uint32_t      m_tried     = 0;     ///< the guides' samples of the last image denoised or tried: once an image
  uint32_t      m_denoised  = 0;     ///< the light's samples of the image in m_output; 0 none of this still
  uint32_t      m_count     = 0;     ///< the denoises of this still recorded
  float         m_threshold = 0.0f;  ///< Keep detail's at the last denoise
};

}  // namespace fv::render
