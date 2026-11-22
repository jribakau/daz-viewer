#include "engine/render/path_trace_pass.hpp"

#include "engine/render/images.hpp"
#include "engine/render/picture.hpp"
#include "engine/render/scene_textures.hpp"
#include "engine/render/sky.hpp"

#include "engine/render/shaders/shader_io.h"

#include "path_trace.slang.h"        // the variants' SPIR-V, compiled from Slang at build time
#include "path_trace_dlss.slang.h"   //
#include "path_trace_still.slang.h"  //
#include "path_trace_time.slang.h"   //

#include <algorithm>
#include <cstddef>
#include <vulkan/vk_enum_string_helper.h>
#include <volk.h>
#include <format>
#include <vector>

namespace fv::render {

namespace {
constexpr uint32_t kGroupSize = 16;  // path_trace.slang's numthreads, in x and y
// a band's rows end on a group's: the dispatch's last group traces none of the next band's
static_assert(kBandRowStep % kGroupSize == 0);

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

static_assert(sizeof(shaderio::GpuPart) == 64);
static_assert(sizeof(shaderio::GpuTexture) == 32);
static_assert(sizeof(shaderio::GpuMaterial) == 352);
static_assert(offsetof(shaderio::GpuMaterial, emissive) == 304);
static_assert(sizeof(shaderio::GpuLight) == 64);
static_assert(sizeof(shaderio::GpuEmitter) == 80);
static_assert(offsetof(shaderio::GpuMaterial, baseColorTexture) == 32);
static_assert(offsetof(shaderio::GpuMaterial, specularColor) == 144);
static_assert(offsetof(shaderio::GpuMaterial, specularColorTexture) == 192);
static_assert(offsetof(shaderio::GpuMaterial, specular2Texture) == 240);
static_assert(offsetof(shaderio::PathFrame, parts) == 240);
static_assert(offsetof(shaderio::PathFrame, jitter) == 288);
static_assert(offsetof(shaderio::PathFrame, pixelAngle) == 304);
static_assert(offsetof(shaderio::PathFrame, lights) == 336);
static_assert(offsetof(shaderio::PathFrame, pixelTimes) == 376);
static_assert(offsetof(shaderio::PathFrame, sky) == 400);
static_assert(offsetof(shaderio::PathFrame, weather) == 408);
static_assert(offsetof(shaderio::PathFrame, world) == 416);
static_assert(sizeof(shaderio::GpuWorld) == 528);
static_assert(sizeof(shaderio::PathFrame) == 944);
static_assert(sizeof(shaderio::PathTracePush) == 24);

}  // namespace

std::string PathTracePass::init(VkDevice device, Variant variant) {
  m_device = device;
  if(VkResult r = makeTextureSetLayout(device, m_textureLayout);
     r != VK_SUCCESS || (r = makeTextureSet(device, m_textureLayout, 0, m_noTexturePool, m_noTextures)) != VK_SUCCESS)
    return std::format("The path tracer's textures' set could not be made ({}).", string_VkResult(r));
  if(const VkResult r = makeSkySetLayout(device, m_setLayouts[1]); r != VK_SUCCESS)
    return std::format("The path tracer's sky set could not be laid out ({}).", string_VkResult(r));
  m_setLayouts[0]                                    = m_textureLayout;
  m_variant                                          = variant;
  std::vector<VkDescriptorSetLayoutBinding> bindings = {
      {.binding = kTlasBinding, .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, .descriptorCount = 1},
      {.binding = kLightBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
      {.binding = kEnvironmentBinding, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1},
      {.binding = kEnvironmentTableBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1},
  };
  if(hasGuides())
    for(uint32_t binding : kGuideBindings)
      bindings.push_back({.binding = binding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1});
  switch(variant) {
    case Variant::DlssFrame:
      return m_pipeline.init(device, "path tracer's DLSS frame", bindings, sizeof(shaderio::PathTracePush),
                             path_trace_dlss_slang, std::span(m_setLayouts));
    case Variant::StillGuides:
      return m_pipeline.init(device, "path tracer's still for its denoiser", bindings, sizeof(shaderio::PathTracePush),
                             path_trace_still_slang, std::span(m_setLayouts));
    case Variant::PixelTime:
      return m_pipeline.init(device, "path tracer's Time view", bindings, sizeof(shaderio::PathTracePush),
                             path_trace_time_slang, std::span(m_setLayouts));
    case Variant::Accumulate:
      break;
  }
  return m_pipeline.init(device, "path tracer", bindings, sizeof(shaderio::PathTracePush), path_trace_slang, std::span(m_setLayouts));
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
  if(hasGuides())
    for(size_t i = 0; i < std::size(kGuideBindings); ++i)
      writes.push_back(storageImage(kGuideBindings[i], &guides[i]));
  const shaderio::PathTracePush push{.frame = in.frame, .sample = in.sample, .guideSample = in.guideSample, .firstRow = in.firstRow};
  const VkDescriptorSet sets[] = {in.textures ? in.textures : m_noTextures, in.sky};
  // its band of the rows: from firstRow down, the rest of them unless it says fewer
  const uint32_t   left = in.extent.height - std::min(in.firstRow, in.extent.height);
  const VkExtent2D band{in.extent.width, in.rows > 0 ? std::min(in.rows, left) : left};
  m_pipeline.dispatch(cmd, writes, &push, band, kGroupSize, sets);
}

void PathTracePass::deinit() {
  m_pipeline.deinit();
  if(m_device) {
    vkDestroyDescriptorPool(m_device, m_noTexturePool, nullptr);  // and its set
    vkDestroyDescriptorSetLayout(m_device, m_textureLayout, nullptr);
    vkDestroyDescriptorSetLayout(m_device, m_setLayouts[1], nullptr);
  }
  m_noTexturePool = VK_NULL_HANDLE;
  m_noTextures    = VK_NULL_HANDLE;
  m_textureLayout = VK_NULL_HANDLE;
  m_setLayouts    = {};
  m_device        = VK_NULL_HANDLE;
}

}  // namespace fv::render
