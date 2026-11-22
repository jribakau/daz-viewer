#pragma once

#include <vulkan/vulkan_core.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace fv::render {

/// A compute shader's pipeline, as each pass has one: one descriptor set, pushed each dispatch
/// (VK_KHR_push_descriptor), and one range of push constants; and the sets after it a pass may bind
/// (set 1 on), whose layouts the pass makes and keeps.
class ComputePipeline {
public:
  ComputePipeline()                                  = default;
  ComputePipeline(const ComputePipeline&)            = delete;
  ComputePipeline& operator=(const ComputePipeline&) = delete;
  ~ComputePipeline() { deinit(); }

  /// Makes the pipeline from `spirv`'s `entry`, every binding seen by the compute stage.
  /// @param name the pass's, for what went wrong ("the path tracer")
  /// @param pushSize the push constants' size in bytes; 0 for none
  /// @return what went wrong, for the user; empty on success
  /// @param moreSets the layouts of sets 1 on, which dispatch() binds
  /// @param entry the entry point's name, of a shader that has several
  [[nodiscard]] std::string init(VkDevice                                      device,
                                 std::string_view                              name,
                                 std::span<const VkDescriptorSetLayoutBinding> bindings,
                                 uint32_t                                      pushSize,
                                 std::span<const uint32_t>                     spirv,
                                 std::span<const VkDescriptorSetLayout>        moreSets = {},
                                 const char*                                   entry    = "main");
  void                      deinit();

  /// Binds the pipeline, pushes `writes` as its set and `push` as its constants, and dispatches enough
  /// `groupSize` x `groupSize` groups to cover `extent`, `depthGroups` of them deep (a volume's)
  /// `moreSets` as sets 1 on
  void dispatch(VkCommandBuffer                       cmd,
                std::span<const VkWriteDescriptorSet> writes,
                const void*                           push,
                VkExtent2D                            extent,
                uint32_t                              groupSize,
                std::span<const VkDescriptorSet>      moreSets    = {},
                uint32_t                              depthGroups = 1) const;

private:
  VkDevice              m_device         = VK_NULL_HANDLE;
  VkDescriptorSetLayout m_setLayout      = VK_NULL_HANDLE;
  VkPipelineLayout      m_pipelineLayout = VK_NULL_HANDLE;
  VkPipeline            m_pipeline       = VK_NULL_HANDLE;
  uint32_t              m_pushSize       = 0;
};

}  // namespace fv::render
