#include "engine/render/develop_pass.hpp"

#include "engine/render/shaders/shader_io.h"

#include "develop.slang.h"  // the pass's SPIR-V, compiled from Slang at build time

#include <iterator>

namespace fv::render {

namespace {
constexpr uint32_t kGroupSize = 16;  // develop.slang's numthreads, in x and y

constexpr uint32_t kLightBinding    = 0;
constexpr uint32_t kPictureBinding  = 1;
constexpr uint32_t kDenoisedBinding = 2;

static_assert(sizeof(shaderio::DevelopPush) == 48);

// A look's tone map as the shader reads it (DevelopPush::toneMap)
uint32_t toneMapOf(scene::Look::ToneMap toneMap) {
  switch(toneMap) {
    case scene::Look::ToneMap::Aces:
      return shaderio::kToneMapAces;
    case scene::Look::ToneMap::Neutral:
      break;
  }
  return shaderio::kToneMapNeutral;
}
}  // namespace

std::string DevelopPass::init(VkDevice device) {
  const VkDescriptorSetLayoutBinding bindings[] = {
      {.binding = kLightBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
      {.binding = kPictureBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
      {.binding = kDenoisedBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
  };
  return m_pipeline.init(device, "develop pass", bindings, sizeof(shaderio::DevelopPush), develop_slang);
}

void DevelopPass::record(VkCommandBuffer cmd, const Inputs& in) const {
  const VkDescriptorImageInfo lightInfo{.imageView = in.light, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkDescriptorImageInfo pictureInfo{.imageView = in.picture, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkDescriptorImageInfo denoisedInfo{.imageView = in.denoised, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkWriteDescriptorSet  writes[] = {
      {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
       .dstBinding      = kLightBinding,
       .descriptorCount = 1,
       .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
       .pImageInfo      = &lightInfo},
      {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
       .dstBinding      = kPictureBinding,
       .descriptorCount = 1,
       .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
       .pImageInfo      = &pictureInfo},
      {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
       .dstBinding      = kDenoisedBinding,
       .descriptorCount = 1,
       .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
       .pImageInfo      = &denoisedInfo},
  };
  const shaderio::DevelopPush push{
      .frameRect  = in.frameRect,
      .size       = glm::uvec2(in.extent.width, in.extent.height),
      .exposure   = in.look.toneMapExposure(),
      .toneMap    = toneMapOf(in.look.toneMap),
      .lightShare = in.lightShare,
      .pad0       = 0.0f,
      .pad1       = 0.0f,
      .pad2       = 0.0f,
  };
  m_pipeline.dispatch(cmd, writes, &push, in.extent, kGroupSize);
}

}  // namespace fv::render
