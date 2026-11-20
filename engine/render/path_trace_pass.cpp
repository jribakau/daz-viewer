#include "engine/render/path_trace_pass.hpp"

#include "engine/render/shaders/shader_io.h"

#include "path_trace.slang.h"  // the pass's SPIR-V, compiled from Slang at build time

#include <cstddef>

namespace fv::render {

namespace {
constexpr uint32_t kGroupSize = 16;  // path_trace.slang's numthreads, in x and y

constexpr uint32_t kTlasBinding             = 0;
constexpr uint32_t kLightBinding            = 1;
constexpr uint32_t kEnvironmentBinding      = 2;
constexpr uint32_t kEnvironmentTableBinding = 3;

static_assert(sizeof(shaderio::GpuPart) == 32);
static_assert(sizeof(shaderio::GpuMaterial) == 32);
static_assert(offsetof(shaderio::PathFrame, parts) == 176);
static_assert(sizeof(shaderio::PathFrame) == 224);
static_assert(sizeof(shaderio::PathTracePush) == 16);
}  // namespace

std::string PathTracePass::init(VkDevice device) {
  const VkDescriptorSetLayoutBinding bindings[] = {
      {.binding = kTlasBinding, .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, .descriptorCount = 1},
      {.binding = kLightBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
      {.binding = kEnvironmentBinding, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1},
      {.binding = kEnvironmentTableBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1},
  };
  return m_pipeline.init(device, "path tracer", bindings, sizeof(shaderio::PathTracePush), path_trace_slang);
}

void PathTracePass::record(VkCommandBuffer cmd, const Inputs& in) const {
  const VkWriteDescriptorSetAccelerationStructureKHR tlasWrite{
      .sType                      = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
      .accelerationStructureCount = 1,
      .pAccelerationStructures    = &in.tlas,
  };
  const VkDescriptorImageInfo lightInfo{.imageView = in.light, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkWriteDescriptorSet  writes[] = {
      {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
       .pNext           = &tlasWrite,
       .dstBinding      = kTlasBinding,
       .descriptorCount = 1,
       .descriptorType  = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR},
      {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
       .dstBinding      = kLightBinding,
       .descriptorCount = 1,
       .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
       .pImageInfo      = &lightInfo},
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
  const shaderio::PathTracePush push{.frame = in.frame, .sample = in.sample, .pad = 0};
  m_pipeline.dispatch(cmd, writes, &push, in.extent, kGroupSize);
}

}  // namespace fv::render
