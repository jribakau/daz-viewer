#pragma once

#include "engine/render/compute_pipeline.hpp"

#include <cstdint>
#include <string>

namespace fv::render {

/// The path tracer (shaders/path_trace.slang), as one of two variants: a sample of each pixel's light
/// a dispatch, added to the light image's running mean; or a frame for DLSS Ray Reconstruction (one
/// sample at the network's input size, written with its guides). What it traces, reads and writes,
/// the renderer gives it each frame.
class PathTracePass {
public:
  enum class Variant {
    Accumulate,  ///< path_trace.slang
    DlssFrame,   ///< path_trace_dlss.slang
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
    // DlssFrame's guides, at `extent`
    VkImageView diffuseAlbedo   = VK_NULL_HANDLE;  ///< RGBA8
    VkImageView specularAlbedo  = VK_NULL_HANDLE;  ///< RGBA16F
    VkImageView normalRoughness = VK_NULL_HANDLE;  ///< RGBA16F
    VkImageView motion          = VK_NULL_HANDLE;  ///< RG16F
    VkImageView depth           = VK_NULL_HANDLE;  ///< R32F
  };

  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(VkDevice device, Variant variant);
  void                      deinit() { m_pipeline.deinit(); }

  /// Records the dispatch. The caller makes the images readable and writable and the frame's data
  /// visible to compute shaders before it, and waits for the images' writes after it.
  void record(VkCommandBuffer cmd, const Inputs& in) const;

private:
  ComputePipeline m_pipeline;
  Variant         m_variant = Variant::Accumulate;
};

}  // namespace fv::render
