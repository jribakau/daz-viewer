#pragma once

#include "engine/render/render_settings.hpp"

#include <glm/glm.hpp>
#include <vulkan/vulkan_core.h>

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace fv::render {

/// DLSS Ray Reconstruction (NVIDIA's NGX): a network that denoises a path tracer's one sample a
/// pixel and upscales it, from the frame's sample, its guides (the surfaces' albedos, normals and
/// roughness, depth, motion) and its own history. NGX starts once, and makes a network for each use:
/// the moving view's, and the still's denoiser's. Ported from the old renderer's wrapper
/// (dlss_wrapper.cpp, NVIDIA's). NGX's types stay in the .cpp, so its headers aren't anyone else's.
class RayReconstruction {
public:
  /// What a network is for
  enum class Network {
    Moving,  ///< the moving view: one sample a frame, upscaled from about two thirds across (inputSize)
    Still,   ///< the still's denoiser: its light at its own size (DLAA), in a network of its own preset
  };

  /// What one evaluation reads and writes: each an image and its view, in VK_IMAGE_LAYOUT_GENERAL
  struct Image {
    VkImage     image  = VK_NULL_HANDLE;
    VkImageView view   = VK_NULL_HANDLE;
    VkFormat    format = VK_FORMAT_UNDEFINED;
  };
  struct Images {
    Image color;          ///< the sample's light, at the input size
    Image diffuseAlbedo;  ///< at the input size, as the rest of the guides
    Image specularAlbedo;
    Image normalRoughness;  ///< a world-space normal and its perceptual roughness in w
    Image motion;           ///< in pixels, to where the point was in the frame before
    Image depth;            ///< as the viewToClip matrix puts it (z / w, 1 where nothing is hit)
    Image output;           ///< the denoised light, at the output size
  };
  /// The frame's camera and what NGX must know of it
  struct Frame {
    glm::vec2 jitter      = glm::vec2(0.0f);  ///< where in its pixel the sample was taken, from the centre
    glm::mat4 worldToView = glm::mat4(1.0f);  ///< unjittered, as the motion was found
    glm::mat4 viewToClip  = glm::mat4(1.0f);
    bool      reset       = false;  ///< drop the history: what it showed doesn't hold
  };

  RayReconstruction();
  RayReconstruction(const RayReconstruction&)            = delete;
  RayReconstruction& operator=(const RayReconstruction&) = delete;
  ~RayReconstruction();

  /// The Vulkan extensions NGX needs on the instance: names it must be made with for Ray
  /// Reconstruction to run. Empty when NGX can't say.
  static std::vector<std::string> instanceExtensions();
  /// The ones it needs on the device, likewise
  static std::span<const char* const> deviceExtensions();

  /// Starts NGX on the device and asks it for Ray Reconstruction.
  /// @return why it isn't available (no NGX, a GPU or driver without it); empty when it is
  [[nodiscard]] std::string init(VkInstance instance, VkPhysicalDevice gpu, VkDevice device);
  /// Drops the network and stops NGX
  void deinit();
  /// Whether init() found Ray Reconstruction here
  bool available() const;

  /// The size NGX would denoise up to `output` from in `mode`; zero when it can't say (an output too
  /// small for it)
  VkExtent2D inputSize(VkExtent2D output, RenderSettings::DlssMode mode) const;
  /// Makes `network` for `input` to `output`, recorded into `cmd`, in place of the one it was: the
  /// Moving one in `mode` (the one `input` was asked in) with `preset`; the Still's at its own size, in
  /// a mode and preset of its own.
  /// @return what went wrong; empty on success
  [[nodiscard]] std::string create(Network                    network,
                                   VkCommandBuffer            cmd,
                                   VkExtent2D                 input,
                                   VkExtent2D                 output,
                                   RenderSettings::DlssMode   mode   = RenderSettings::DlssMode::Dlaa,
                                   RenderSettings::DlssPreset preset = RenderSettings::DlssPreset::Default);
  /// Drops `network`, once no frame in flight uses it; NGX stays started
  void release(Network network);
  /// The network's sizes; zero before create()
  VkExtent2D createdInput(Network network) const;
  VkExtent2D createdOutput(Network network) const;

  /// Records one evaluation of `network` into `cmd`: `images` in, the output out.
  /// @return what went wrong; empty on success
  [[nodiscard]] std::string evaluate(Network network, VkCommandBuffer cmd, const Images& images, const Frame& frame);

private:
  struct Impl;
  std::unique_ptr<Impl> m_impl;
};

}  // namespace fv::render
