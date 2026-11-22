#include "engine/render/compute_pipeline.hpp"

#include <nvvk/compute_pipeline.hpp>

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <format>
#include <vector>

namespace fv::render {

std::string ComputePipeline::init(VkDevice                                      device,
                                  std::string_view                              name,
                                  std::span<const VkDescriptorSetLayoutBinding> bindings,
                                  uint32_t                                      pushSize,
                                  std::span<const uint32_t>                     spirv,
                                  std::span<const VkDescriptorSetLayout>        moreSets,
                                  const char*                                   entry) {
  m_device   = device;
  m_pushSize = pushSize;

  std::vector<VkDescriptorSetLayoutBinding> computeBindings(bindings.begin(), bindings.end());
  for(VkDescriptorSetLayoutBinding& binding : computeBindings)
    binding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  const VkDescriptorSetLayoutCreateInfo setInfo{
      .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
      .flags        = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT,
      .bindingCount = uint32_t(computeBindings.size()),
      .pBindings    = computeBindings.data(),
  };
  if(const VkResult r = vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &m_setLayout); r != VK_SUCCESS)
    return std::format("The {}'s descriptor layout could not be made ({}).", name, string_VkResult(r));

  std::vector<VkDescriptorSetLayout> setLayouts = {m_setLayout};
  setLayouts.insert(setLayouts.end(), moreSets.begin(), moreSets.end());
  const VkPushConstantRange        pushRange{.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT, .offset = 0, .size = pushSize};
  const VkPipelineLayoutCreateInfo layoutInfo{
      .sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
      .setLayoutCount         = uint32_t(setLayouts.size()),
      .pSetLayouts            = setLayouts.data(),
      .pushConstantRangeCount = pushSize > 0 ? 1u : 0u,
      .pPushConstantRanges    = &pushRange,
  };
  if(const VkResult r = vkCreatePipelineLayout(device, &layoutInfo, nullptr, &m_pipelineLayout); r != VK_SUCCESS)
    return std::format("The {}'s pipeline layout could not be made ({}).", name, string_VkResult(r));

  const VkShaderModuleCreateInfo moduleInfo{
      .sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .codeSize = spirv.size_bytes(),
      .pCode    = spirv.data(),
  };
  const VkComputePipelineCreateInfo pipelineInfo{
      .sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
      .stage  = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                 .pNext = &moduleInfo,
                 .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                 .pName = entry},
      .layout = m_pipelineLayout,
  };
  if(const VkResult r = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &m_pipeline); r != VK_SUCCESS)
    return std::format("The {}'s pipeline could not be made ({}).", name, string_VkResult(r));
  return {};
}

void ComputePipeline::deinit() {
  if(!m_device)
    return;
  vkDestroyPipeline(m_device, m_pipeline, nullptr);
  vkDestroyPipelineLayout(m_device, m_pipelineLayout, nullptr);
  vkDestroyDescriptorSetLayout(m_device, m_setLayout, nullptr);
  m_pipeline       = VK_NULL_HANDLE;
  m_pipelineLayout = VK_NULL_HANDLE;
  m_setLayout      = VK_NULL_HANDLE;
  m_device         = VK_NULL_HANDLE;
}

void ComputePipeline::dispatch(VkCommandBuffer                       cmd,
                               std::span<const VkWriteDescriptorSet> writes,
                               const void*                           push,
                               VkExtent2D                            extent,
                               uint32_t                              groupSize,
                               std::span<const VkDescriptorSet>      moreSets,
                               uint32_t                              depthGroups) const {
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline);
  if(!writes.empty())  // a pass that reads only through addresses pushes no set
    vkCmdPushDescriptorSet(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipelineLayout, 0, uint32_t(writes.size()), writes.data());
  if(!moreSets.empty())
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipelineLayout, 1, uint32_t(moreSets.size()),
                            moreSets.data(), 0, nullptr);
  if(m_pushSize > 0)
    vkCmdPushConstants(cmd, m_pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, m_pushSize, push);
  const VkExtent2D groups = nvvk::getGroupCounts(extent, groupSize);
  vkCmdDispatch(cmd, groups.width, groups.height, depthGroups);
}

}  // namespace fv::render
