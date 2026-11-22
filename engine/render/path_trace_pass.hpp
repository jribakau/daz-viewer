#pragma once

#include "engine/render/compute_pipeline.hpp"

#include <array>
#include <cstdint>
#include <string>

namespace fv::render {

/// The path tracer (shaders/path_trace.slang), as one of four variants: a sample of each pixel's light
/// a dispatch, added to the light image's running mean; the same with the still denoiser's guides
/// averaged beside it; a frame for DLSS Ray Reconstruction (one sample at the network's input size,
/// written with its guides); or Display › Time's still, each sample timed by the GPU's clock. What it
/// traces, reads and writes, the renderer gives it each frame.
class PathTracePass {
public:
  enum class Variant {
    Accumulate,   ///< path_trace.slang
    StillGuides,  ///< path_trace_still.slang
    DlssFrame,    ///< path_trace_dlss.slang
    PixelTime,    ///< path_trace_time.slang: only on a GPU with VK_KHR_shader_clock's device clock
  };

  /// What one dispatch reads and writes; the images in VK_IMAGE_LAYOUT_GENERAL
  struct Inputs {
    VkAccelerationStructureKHR tlas  = VK_NULL_HANDLE;  ///< the scene's, or an empty one
    VkImageView                light = VK_NULL_HANDLE;  ///< Accumulate: linear RGBA32F; DlssFrame: the sample, RGBA16F
    VkDescriptorImageInfo      environment      = {};   ///< the environment's image (its alpha the pdf) and sampler
    VkDescriptorBufferInfo     environmentTable = {};   ///< its alias table (EnvironmentMap::tableDescriptor)
    VkDeviceAddress            frame            = 0;  ///< this frame's shaderio::PathFrame, written before the dispatch
    uint32_t                   sample = 0;   ///< which sample this is: 0 starts the light over (DlssFrame: which frame)
    VkExtent2D                 extent = {};  ///< the light image's size
    /// The band of its rows this dispatch traces, from `firstRow` down, `rows` of them (0: the rest): a
    /// large picture's sample is traced a band at a time (Renderer's kMostDispatchPixels)
    uint32_t firstRow = 0;
    uint32_t rows     = 0;
    VkDescriptorSet textures = VK_NULL_HANDLE;  ///< the scene's textures' set (GpuScene::textureSet); none: a set of none
    uint32_t guideSample = 0;  ///< StillGuides: which sample of the guides this is, 0 starting them over
    // the guides, at `extent`: DlssFrame's, or StillGuides' means (all RGBA32F but the R32F)
    VkImageView diffuseAlbedo   = VK_NULL_HANDLE;  ///< DlssFrame: RGBA8
    VkImageView specularAlbedo  = VK_NULL_HANDLE;  ///< DlssFrame: RGBA16F
    VkImageView normalRoughness = VK_NULL_HANDLE;  ///< DlssFrame: RGBA16F
    VkImageView motion          = VK_NULL_HANDLE;  ///< DlssFrame only: RG16F
    VkImageView moments = VK_NULL_HANDLE;  ///< StillGuides only: the mean of the light's luminance squared, R32F
    VkImageView depth   = VK_NULL_HANDLE;  ///< R32F; StillGuides: the nearest
    VkDescriptorSet sky = VK_NULL_HANDLE;  ///< the physical sky's set (Sky::set): its tables and clouds, stand-ins without one
  };

  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(VkDevice device, Variant variant);
  void                      deinit();

  /// Records the dispatch. The caller makes the images readable and writable and the frame's data
  /// visible to compute shaders before it, and waits for the images' writes after it.
  void record(VkCommandBuffer cmd, const Inputs& in) const;

private:
  /// Whether the variant writes the guides (DlssFrame, StillGuides)
  bool hasGuides() const { return m_variant == Variant::DlssFrame || m_variant == Variant::StillGuides; }

  ComputePipeline       m_pipeline;
  Variant               m_variant       = Variant::Accumulate;
  VkDevice              m_device        = VK_NULL_HANDLE;
  VkDescriptorSetLayout m_textureLayout = VK_NULL_HANDLE;  ///< set 1's (scene_textures.hpp)
  /// sets 1 and 2's: the textures' and the sky's (render/sky.hpp)
  std::array<VkDescriptorSetLayout, 2> m_setLayouts{};
  VkDescriptorPool                     m_noTexturePool = VK_NULL_HANDLE;
  VkDescriptorSet                      m_noTextures    = VK_NULL_HANDLE;  ///< what it reads without a scene's
};

}  // namespace fv::render
