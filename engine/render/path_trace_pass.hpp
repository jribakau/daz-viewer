#pragma once

#include "engine/render/compute_pipeline.hpp"

#include <cstdint>
#include <string>

namespace fv::render {

/// The path tracer (shaders/path_trace.slang): one sample of each pixel's light a dispatch, added to
/// the light image's running mean. What it traces, reads and writes, the renderer gives it each frame.
class PathTracePass {
public:
  /// What one dispatch reads and writes
  struct Inputs {
    VkAccelerationStructureKHR tlas             = VK_NULL_HANDLE;  ///< the scene's, or an empty one
    VkImageView                light            = VK_NULL_HANDLE;  ///< linear RGBA32F, in VK_IMAGE_LAYOUT_GENERAL
    VkDescriptorImageInfo      environment      = {};  ///< the environment's image (its alpha the pdf) and sampler
    VkDescriptorBufferInfo     environmentTable = {};  ///< its alias table (EnvironmentMap::tableDescriptor)
    VkDeviceAddress            frame            = 0;  ///< this frame's shaderio::PathFrame, written before the dispatch
    uint32_t                   sample           = 0;  ///< which sample this is: 0 starts the light over
    VkExtent2D                 extent           = {};  ///< the light image's size
  };

  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(VkDevice device);
  void                      deinit() { m_pipeline.deinit(); }

  /// Records the dispatch. The caller makes the light readable and writable and the frame's data
  /// visible to compute shaders before it, and waits for the light's writes after it.
  void record(VkCommandBuffer cmd, const Inputs& in) const;

private:
  ComputePipeline m_pipeline;
};

}  // namespace fv::render
