#pragma once

#include <vulkan/vulkan_core.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace fv::render {

/// A compute shader's pipeline, as each pass has one: one descriptor set, pushed each dispatch
/// (VK_KHR_push_descriptor), and one range of push constants.
class ComputePipeline {
public:
  ComputePipeline()                                  = default;
  ComputePipeline(const ComputePipeline&)            = delete;
  ComputePipeline& operator=(const ComputePipeline&) = delete;
  ~ComputePipeline() { deinit(); }

  /// Makes the pipeline from `spirv`'s "main", every binding seen by the compute stage.
  /// @param name the pass's, for what went wrong ("the path tracer")
  /// @param pushSize the push constants' size in bytes; 0 for none
  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(VkDevice                                      device,
                                 std::string_view                              name,
                                 std::span<const VkDescriptorSetLayoutBinding> bindings,
                                 uint32_t                                      pushSize,
                                 std::span<const uint32_t>                     spirv);
  void                      deinit();

  /// Binds the pipeline, pushes `writes` as its set and `push` as its constants, and dispatches enough
  /// `groupSize` x `groupSize` groups to cover `extent`
  void dispatch(VkCommandBuffer cmd, std::span<const VkWriteDescriptorSet> writes, const void* push, VkExtent2D extent, uint32_t groupSize) const;

private:
  VkDevice              m_device         = VK_NULL_HANDLE;
  VkDescriptorSetLayout m_setLayout      = VK_NULL_HANDLE;
  VkPipelineLayout      m_pipelineLayout = VK_NULL_HANDLE;
  VkPipeline            m_pipeline       = VK_NULL_HANDLE;
  uint32_t              m_pushSize       = 0;
};

}  // namespace fv::render
