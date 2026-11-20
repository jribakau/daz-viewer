#include "engine/render/path_trace_pass.hpp"

#include "engine/render/images.hpp"

#include "engine/render/shaders/shader_io.h"

#include "path_trace.slang.h"        // the variants' SPIR-V, compiled from Slang at build time
#include "path_trace_dlss.slang.h"   //
#include "path_trace_still.slang.h"  //

#include <cstddef>
#include <vector>

namespace fv::render {

namespace {
constexpr uint32_t kGroupSize = 16;  // path_trace.slang's numthreads, in x and y

constexpr uint32_t kTlasBinding             = 0;
constexpr uint32_t kLightBinding            = 1;  // DlssFrame: the sample
constexpr uint32_t kEnvironmentBinding      = 2;
constexpr uint32_t kEnvironmentTableBinding = 3;
// the guides: DlssFrame's and StillGuides', the one's motion where the other has the moments
constexpr uint32_t kDiffuseAlbedoBinding   = 4;
constexpr uint32_t kSpecularAlbedoBinding  = 5;
constexpr uint32_t kNormalRoughnessBinding = 6;
constexpr uint32_t kMotionBinding          = 7;  // DlssFrame
constexpr uint32_t kMomentsBinding         = 7;  // StillGuides
constexpr uint32_t kDepthBinding           = 8;
static_assert(kMotionBinding == kMomentsBinding);
constexpr uint32_t kGuideBindings[] = {kDiffuseAlbedoBinding, kSpecularAlbedoBinding, kNormalRoughnessBinding,
                                       kMotionBinding, kDepthBinding};

static_assert(sizeof(shaderio::GpuPart) == 32);
static_assert(sizeof(shaderio::GpuMaterial) == 32);
static_assert(offsetof(shaderio::PathFrame, parts) == 240);
static_assert(offsetof(shaderio::PathFrame, jitter) == 288);
static_assert(sizeof(shaderio::PathFrame) == 304);
static_assert(sizeof(shaderio::PathTracePush) == 16);

}  // namespace

std::string PathTracePass::init(VkDevice device, Variant variant) {
  m_variant                                          = variant;
  std::vector<VkDescriptorSetLayoutBinding> bindings = {
      {.binding = kTlasBinding, .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, .descriptorCount = 1},
      {.binding = kLightBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
      {.binding = kEnvironmentBinding, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1},
      {.binding = kEnvironmentTableBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1},
  };
  if(variant != Variant::Accumulate)
    for(uint32_t binding : kGuideBindings)
      bindings.push_back({.binding = binding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1});
  switch(variant) {
    case Variant::DlssFrame:
      return m_pipeline.init(device, "path tracer's DLSS frame", bindings, sizeof(shaderio::PathTracePush), path_trace_dlss_slang);
    case Variant::StillGuides:
      return m_pipeline.init(device, "path tracer's still for its denoiser", bindings, sizeof(shaderio::PathTracePush),
                             path_trace_still_slang);
    case Variant::Accumulate:
      break;
  }
  return m_pipeline.init(device, "path tracer", bindings, sizeof(shaderio::PathTracePush), path_trace_slang);
}

void PathTracePass::record(VkCommandBuffer cmd, const Inputs& in) const {
  const VkWriteDescriptorSetAccelerationStructureKHR tlasWrite{
      .sType                      = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
      .accelerationStructureCount = 1,
      .pAccelerationStructures    = &in.tlas,
  };
  auto general = [](VkImageView view) {
    return VkDescriptorImageInfo{.imageView = view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  };
  const VkDescriptorImageInfo lightInfo = general(in.light);
  const VkDescriptorImageInfo guides[] = {general(in.diffuseAlbedo), general(in.specularAlbedo), general(in.normalRoughness),
                                          general(m_variant == Variant::StillGuides ? in.moments : in.motion), general(in.depth)};
  std::vector<VkWriteDescriptorSet> writes = {
      {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
       .pNext           = &tlasWrite,
       .dstBinding      = kTlasBinding,
       .descriptorCount = 1,
       .descriptorType  = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR},
      storageImage(kLightBinding, &lightInfo),
      {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
       .dstBinding      = kEnvironmentBinding,
       .descriptorCount = 1,
       .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
       .pImageInfo      = &in.environment},
      {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
       .dstBinding      = kEnvironmentTableBinding,
       .descriptorCount = 1,
       .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
       .pBufferInfo     = &in.environmentTable},
  };
  if(m_variant != Variant::Accumulate)
    for(size_t i = 0; i < std::size(kGuideBindings); ++i)
      writes.push_back(storageImage(kGuideBindings[i], &guides[i]));
  const shaderio::PathTracePush push{.frame = in.frame, .sample = in.sample, .guideSample = in.guideSample};
  m_pipeline.dispatch(cmd, writes, &push, in.extent, kGroupSize);
}

}  // namespace fv::render
