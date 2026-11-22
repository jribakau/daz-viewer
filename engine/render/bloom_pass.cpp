#include "engine/render/bloom_pass.hpp"

#include "engine/render/device.hpp"
#include "engine/render/images.hpp"
#include "engine/render/shaders/bloom.h"
#include "engine/render/shaders/shader_io.h"

#include "bloom.slang.h"  // the pass's SPIR-V, compiled from Slang at build time

#include <nvutils/logger.hpp>
#include <nvvk/barriers.hpp>
#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <tuple>

namespace fv::render {

namespace {
constexpr uint32_t kGroupSize = 16;  // bloom.slang's numthreads, in x and y

constexpr uint32_t kABinding   = 0;
constexpr uint32_t kBBinding   = 1;
constexpr uint32_t kOutBinding = 2;

// The levels' and the star's format: half floats, as the old renderer's; the light the pyramid takes
// in is held under kBloomLimit, far inside their range
constexpr VkFormat          kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkImageUsageFlags kUsage  = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

static_assert(sizeof(shaderio::BloomPush) == 56);

// A level's size, `level` halvings below a picture `extent` big
VkExtent2D levelSize(VkExtent2D extent, int level) {
  return {uint32_t(shaderio::bloomLevelSide(int(extent.width), level)),
          uint32_t(shaderio::bloomLevelSide(int(extent.height), level))};
}

// One texel of an image `extent` big, in its uv
glm::vec2 texelOf(VkExtent2D extent) {
  return {1.0f / float(extent.width), 1.0f / float(extent.height)};
}

VkExtent2D extentOf(const nvvk::Image& image) {
  return {image.extent.width, image.extent.height};
}
}  // namespace

std::string BloomPass::init(Device& device, VkSampler sampler) {
  m_device                                      = &device;
  m_alloc                                       = &device.allocator();
  m_sampler                                     = sampler;
  const VkDescriptorSetLayoutBinding bindings[] = {
      {.binding = kABinding, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1},
      {.binding = kBBinding, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1},
      {.binding = kOutBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
  };
  const VkDevice dev = device.context().getDevice();
  for(auto [pipeline, name, entry] :
      {std::tuple{&m_down, "bloom's downsample", "bloomDown"}, std::tuple{&m_up, "bloom's glow", "bloomUp"},
       std::tuple{&m_starLines, "bloom's star", "bloomStar"}})
    if(std::string error = pipeline->init(dev, name, bindings, sizeof(shaderio::BloomPush), bloom_slang, {}, entry);
       !error.empty())
      return error;
  return {};
}

void BloomPass::deinit() {
  release();
  m_extent = {};
  m_down.deinit();
  m_up.deinit();
  m_starLines.deinit();
  m_alloc  = nullptr;
  m_device = nullptr;
}

void BloomPass::release() {
  if(!m_alloc)
    return;
  for(Level& level : m_levels) {
    m_alloc->destroyImage(level.down);
    m_alloc->destroyImage(level.up);
  }
  m_levels.clear();
  m_alloc->destroyImage(m_star);
}

uint64_t BloomPass::imageBytes(VkExtent2D extent) {
  // ensure()'s: a level's two images, each level down, and the star
  const int levels = shaderio::bloomLevels(int(extent.width), int(extent.height));
  if(levels < shaderio::kBloomStarLevel)
    return 0;
  uint64_t bytes = render::imageBytes(kFormat, levelSize(extent, shaderio::kBloomStarLevel));
  for(int k = 0; k < levels; ++k)
    bytes += 2 * render::imageBytes(kFormat, levelSize(extent, k + 1));
  return bytes;
}

bool BloomPass::ensure(VkCommandBuffer cmd, VkExtent2D extent) {
  if(sameSize(extent, m_extent))
    return !m_levels.empty();
  if(!m_levels.empty()) {
    vkQueueWaitIdle(m_device->queue().queue);  // earlier frames may still read them
    release();
  }
  m_extent         = extent;
  const int levels = shaderio::bloomLevels(int(extent.width), int(extent.height));
  if(levels < shaderio::kBloomStarLevel)
    return false;  // too small to bloom: the picture is developed without it

  m_levels.resize(size_t(levels));
  VkResult r = VK_SUCCESS;
  for(int k = 0; k < levels && r == VK_SUCCESS; ++k) {
    const VkExtent2D size = levelSize(extent, k + 1);
    r                     = makeImage(*m_alloc, m_levels[size_t(k)].down, kFormat, kUsage, size);
    if(r == VK_SUCCESS)
      r = makeImage(*m_alloc, m_levels[size_t(k)].up, kFormat, kUsage, size);
  }
  if(r == VK_SUCCESS)
    r = makeImage(*m_alloc, m_star, kFormat, kUsage, levelSize(extent, shaderio::kBloomStarLevel));
  if(r != VK_SUCCESS) {
    LOGE("Renderer: bloom's %u x %u images could not be made (%s); the picture is developed without it\n", extent.width,
         extent.height, string_VkResult(r));
    release();
    return false;
  }

  // each frame writes them whole before it reads them: what they held when made doesn't matter
  nvvk::BarrierContainer barriers;
  const auto             general = [&](const nvvk::Image& image) {
    barriers.imageBarriers.push_back(nvvk::makeImageMemoryBarrier({.image        = image.image,
                                                                   .oldLayout    = VK_IMAGE_LAYOUT_UNDEFINED,
                                                                   .newLayout    = VK_IMAGE_LAYOUT_GENERAL,
                                                                   .srcStageMask = VK_PIPELINE_STAGE_2_NONE,
                                                                   .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                                                   .srcAccessMask = VK_ACCESS_2_NONE,
                                                                   .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT}));
  };
  for(const Level& level : m_levels) {
    general(level.down);
    general(level.up);
  }
  general(m_star);
  barriers.cmdPipelineBarrier(cmd, 0);
  return true;
}

VkDescriptorImageInfo BloomPass::sampled(const nvvk::Image& image) const {
  return {.sampler = m_sampler, .imageView = image.descriptor.imageView, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
}

void BloomPass::dispatch(VkCommandBuffer              cmd,
                         const ComputePipeline&       pipeline,
                         const shaderio::BloomPush&   push,
                         const VkDescriptorImageInfo& a,
                         const VkDescriptorImageInfo& b,
                         const nvvk::Image&           out) const {
  const VkDescriptorImageInfo outInfo{.imageView = out.descriptor.imageView, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkWriteDescriptorSet  writes[] = {sampledImage(kABinding, &a), sampledImage(kBBinding, &b),
                                          storageImage(kOutBinding, &outInfo)};
  pipeline.dispatch(cmd, writes, &push, extentOf(out), kGroupSize);
  // read by the next level, or by the stages after bloom
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

void BloomPass::record(VkCommandBuffer cmd, const Inputs& in) const {
  // down: the light into the first level, in the tone map's white and held under the limit; each level
  // into the next
  for(size_t k = 0; k < m_levels.size(); ++k) {
    const bool                  fromLight = k == 0;
    const VkDescriptorImageInfo a         = fromLight ? in.still : sampled(m_levels[k - 1].down);
    const VkDescriptorImageInfo b         = fromLight ? in.denoised : a;
    const shaderio::BloomPush   push{
        .size       = glm::uvec2(m_levels[k].down.extent.width, m_levels[k].down.extent.height),
        .aTexel     = texelOf(fromLight ? in.extent : extentOf(m_levels[k - 1].down)),
        .bTexel     = texelOf(fromLight ? in.extent : extentOf(m_levels[k - 1].down)),
        .scale      = fromLight ? in.exposure : 1.0f,
        .limit      = fromLight ? shaderio::kBloomLimit : 0.0f,
        .lightShare = fromLight ? in.lightShare : 1.0f,
    };
    dispatch(cmd, m_down, push, a, b, m_levels[k].down);
  }

  // the star, on its level
  if(in.star) {
    const nvvk::Image&        level = m_levels[shaderio::kBloomStarLevel - 1].down;
    const shaderio::BloomPush push{
        .size     = glm::uvec2(level.extent.width, level.extent.height),
        .aTexel   = texelOf(extentOf(level)),
        .blades   = in.blades,
        .rotation = in.bladeRotation,
        .starStep = shaderio::kBloomStarLength * float(level.extent.height) / float(shaderio::kBloomStarTaps),
    };
    dispatch(cmd, m_starLines, push, sampled(level), sampled(level), m_star);
  }

  // up: each level's glow from the coarser one's, the coarsest's its own level
  for(size_t k = m_levels.size() - 1; k-- > 0;) {
    const nvvk::Image&        coarse = k + 1 == m_levels.size() - 1 ? m_levels[k + 1].down : m_levels[k + 1].up;
    const shaderio::BloomPush push{
        .size   = glm::uvec2(m_levels[k].up.extent.width, m_levels[k].up.extent.height),
        .aTexel = texelOf(extentOf(m_levels[k].down)),
        .bTexel = texelOf(extentOf(coarse)),
        .tail   = shaderio::kBloomTail,
    };
    dispatch(cmd, m_up, push, sampled(m_levels[k].down), sampled(coarse), m_levels[k].up);
  }
}

}  // namespace fv::render
