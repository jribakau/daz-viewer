#include "engine/render/scene_textures.hpp"

#include <volk.h>

#include <algorithm>

namespace fv::render {

VkResult makeTextureSetLayout(VkDevice device, VkDescriptorSetLayout& layout) {
  // a set holds as many as its scene has, and those it holds needn't all be written
  const VkDescriptorBindingFlags flags = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT;
  const VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo{
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO, .bindingCount = 1, .pBindingFlags = &flags};
  const VkDescriptorSetLayoutBinding    binding{.binding         = 0,
                                                .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                                .descriptorCount = kMaxTextures,
                                                .stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT};
  const VkDescriptorSetLayoutCreateInfo info{
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .pNext = &flagsInfo, .bindingCount = 1, .pBindings = &binding};
  return vkCreateDescriptorSetLayout(device, &info, nullptr, &layout);
}

VkResult makeTextureSet(VkDevice device, VkDescriptorSetLayout layout, uint32_t count, VkDescriptorPool& pool, VkDescriptorSet& set) {
  const uint32_t                   held = std::max(count, 1u);
  const VkDescriptorPoolSize       size{.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = held};
  const VkDescriptorPoolCreateInfo poolInfo{
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &size};
  if(const VkResult r = vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool); r != VK_SUCCESS)
    return r;
  const VkDescriptorSetVariableDescriptorCountAllocateInfo countInfo{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO,
                                                                     .descriptorSetCount = 1,
                                                                     .pDescriptorCounts  = &held};
  const VkDescriptorSetAllocateInfo setInfo{.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                            .pNext              = &countInfo,
                                            .descriptorPool     = pool,
                                            .descriptorSetCount = 1,
                                            .pSetLayouts        = &layout};
  return vkAllocateDescriptorSets(device, &setInfo, &set);
}

}  // namespace fv::render
