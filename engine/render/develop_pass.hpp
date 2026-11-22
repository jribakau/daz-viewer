#pragma once

#include "engine/render/bloom_pass.hpp"
#include "engine/render/compute_pipeline.hpp"
#include "engine/render/gpu_timer.hpp"
#include "engine/render/local_exposure_pass.hpp"
#include "engine/scene/look.hpp"

#include <glm/glm.hpp>
#include <nvvk/resources.hpp>

#include <array>
#include <string>

namespace fv::render {

class Device;

/// The rows of the matrix the develop pass takes the light through before the tone map: the look's
/// exposure, as its tone map takes it, and its white balance and tint, as the old renderer's
/// (nvpro_core2's getColorCorrectionMatrix, CMCCAT2000): a light of the white balance's colour comes out
/// grey, and at 6500 K with no tint the matrix is the exposure alone.
std::array<glm::vec3, 3> developInputRows(const scene::Look& look);

/// The develop pass (shaders/develop.slang): the frame's light into its picture, in the old renderer's
/// order: a share of the light moved into a lens's glow and star (the look's bloom, BloomPass), each
/// region's level evened (its local exposure, LocalExposurePass), the look's exposure, white balance
/// and tone map, sRGB's encoding, the grade after it (contrast, saturation, vibrance, a vignette over
/// the frame), and the frame guide over that. The light is the accumulation's, Ray Reconstruction's,
/// or a blend of the two: the moving view and the still are developed alike, and the look acts on the
/// light as it is, so a change of it never traces anything again.
class DevelopPass {
public:
  /// What one frame's develop reads and writes
  struct Inputs {
    VkImageView light = VK_NULL_HANDLE;  ///< scene light, linear RGBA32F, sampled and storage, in VK_IMAGE_LAYOUT_GENERAL
    VkImageView picture = VK_NULL_HANDLE;  ///< what the frame shows, in VK_IMAGE_LAYOUT_GENERAL
    /// Ray Reconstruction's light, the picture's size, sampled and storage, in VK_IMAGE_LAYOUT_GENERAL
    VkImageView denoised   = VK_NULL_HANDLE;
    float       lightShare = 1.0f;  ///< how much of the light is `light`'s (1), the rest `denoised`'s
    VkExtent2D  extent     = {};    ///< both images' size
    scene::Look look;
    glm::vec4   frameRect     = glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);  ///< the frame guide's (scene::Framing::rect)
    int         blades        = 0;     ///< the aperture's (scene::Lens::blades): bloom's star crosses its edges
    float       bladeRotation = 0.0f;  ///< its first corner, radians from the picture's right toward its top
    /// How the light is shown (View › Display): a shaderio::kDevelop value. kDevelopFlat's light is display
    /// values; kDevelopSamples' is the still's own, beside `moments`
    uint32_t view = 0;
    /// The picture for an HDR display, RGBA16F the picture's size, in VK_IMAGE_LAYOUT_GENERAL: written too
    /// where `hdrPeak` (the display's peak in SDR whites) is above 0
    VkImageView hdr     = VK_NULL_HANDLE;
    float       hdrPeak = 0.0f;
    /// kDevelopSamples: the still's moments (StillDenoiser::Guides::moments, R32F, in VK_IMAGE_LAYOUT_GENERAL)
    /// and the samples they are the mean of; none: the picture as it is
    VkImageView moments       = VK_NULL_HANDLE;
    uint32_t    guideSamples  = 0;
    uint32_t    samples       = 0;     ///< in the still's light
    uint32_t    maxSamples    = 0;     ///< the still stops at
    float       keepThreshold = 0.0f;  ///< Keep detail's, in the scene's light (stillKeepThreshold)
  };

  DevelopPass()                              = default;
  DevelopPass(const DevelopPass&)            = delete;
  DevelopPass& operator=(const DevelopPass&) = delete;
  ~DevelopPass() { deinit(); }

  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(Device& device);
  void                      deinit();

  /// Records the frame's develop: bloom and local exposure where the look has them, then the picture.
  /// The caller makes the light's writes visible to compute shaders and the picture writable before
  /// it, and waits for the picture's writes after it.
  void record(VkCommandBuffer cmd, const Inputs& in);

  /// Starts the GPU's times over, for a still starting
  void resetTimes();
  /// The GPU's mean times a frame since resetTimes(), for the log: the picture's, and bloom's and local
  /// exposure's where they drew
  std::string times() const;

private:
  Device*   m_device  = nullptr;
  VkSampler m_sampler = VK_NULL_HANDLE;  ///< the light and the glow read linearly, clamped to the edge
  /// What the moments' binding holds where there are none: a texel, never read (made GENERAL by the
  /// first frame, m_noMomentsReady)
  nvvk::Image       m_noMoments;
  bool              m_noMomentsReady = false;
  ComputePipeline   m_pipeline;
  BloomPass         m_bloom;
  LocalExposurePass m_localExposure;
  GpuTimer          m_timer, m_bloomTimer, m_localExposureTimer;
};

}  // namespace fv::render
