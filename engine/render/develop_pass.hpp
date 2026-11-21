#pragma once

#include "engine/render/compute_pipeline.hpp"
#include "engine/scene/look.hpp"

#include <glm/glm.hpp>

#include <array>
#include <string>

namespace fv::render {

/// The rows of the matrix the develop pass takes the light through before the tone map: the look's
/// exposure, as its tone map takes it, and its white balance and tint, as the old renderer's
/// (nvpro_core2's getColorCorrectionMatrix, CMCCAT2000): a light of the white balance's colour comes out
/// grey, and at 6500 K with no tint the matrix is the exposure alone.
std::array<glm::vec3, 3> developInputRows(const scene::Look& look);

/// The develop pass (shaders/develop.slang): the frame's light into its picture, through the look's
/// exposure, white balance and tone map, sRGB's encoding, the grade after it (contrast, saturation,
/// vibrance, a vignette over the frame), and the frame guide over that. The light is the
/// accumulation's, Ray Reconstruction's, or a blend of the two.
class DevelopPass {
public:
  /// What one dispatch reads and writes
  struct Inputs {
    VkImageView light   = VK_NULL_HANDLE;  ///< scene light, linear RGBA32F, in VK_IMAGE_LAYOUT_GENERAL
    VkImageView picture = VK_NULL_HANDLE;  ///< what the frame shows, in VK_IMAGE_LAYOUT_GENERAL
    VkImageView denoised = VK_NULL_HANDLE;  ///< Ray Reconstruction's light, the picture's size, in VK_IMAGE_LAYOUT_GENERAL
    float       lightShare = 1.0f;          ///< how much of the light is `light`'s (1), the rest `denoised`'s
    VkExtent2D  extent     = {};            ///< both images' size
    scene::Look look;
    glm::vec4   frameRect = glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);  ///< the frame guide's (scene::Framing::rect)
  };

  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(VkDevice device);
  void                      deinit() { m_pipeline.deinit(); }

  /// Records the dispatch. The caller makes the light's writes visible to compute shaders and the
  /// picture writable before it, and waits for the picture's writes after it.
  void record(VkCommandBuffer cmd, const Inputs& in) const;

private:
  ComputePipeline m_pipeline;
};

}  // namespace fv::render
