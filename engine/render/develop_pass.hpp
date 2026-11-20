#pragma once

#include "engine/render/compute_pipeline.hpp"
#include "engine/scene/look.hpp"

#include <glm/glm.hpp>

#include <string>

namespace fv::render {

/// The develop pass (shaders/develop.slang): the frame's light into its picture, through the look's
/// exposure and tone map, sRGB's encoding, and the frame guide over it. The light is the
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
