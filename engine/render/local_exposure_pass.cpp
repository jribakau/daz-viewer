#include "engine/render/local_exposure_pass.hpp"

#include "engine/render/device.hpp"
#include "engine/render/images.hpp"
#include "engine/render/shaders/local_exposure.h"
#include "engine/render/shaders/shader_io.h"

#include "local_exposure.slang.h"  // the pass's SPIR-V, compiled from Slang at build time

#include <nvutils/logger.hpp>
#include <nvvk/barriers.hpp>
#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

namespace fv::render {

namespace {
constexpr uint32_t kLightBinding    = 0;
constexpr uint32_t kDenoisedBinding = 1;
constexpr uint32_t kGlowBinding     = 2;
constexpr uint32_t kStarBinding     = 3;

static_assert(sizeof(shaderio::LocalExposurePush) == 40);

// The grid's cells across and down a picture `extent` big
VkExtent2D cellsOf(VkExtent2D extent) {
  const int cell = shaderio::localExposureCellSize(int(extent.height));
  return {uint32_t(shaderio::localExposureCells(int(extent.width), cell)),
          uint32_t(shaderio::localExposureCells(int(extent.height), cell))};
}
}  // namespace

std::string LocalExposurePass::init(Device& device) {
  m_device = &device;
  m_alloc  = &device.allocator();
  // the blur reads none of them, but shares the splat's layout
  const VkDescriptorSetLayoutBinding bindings[] = {
      {.binding = kLightBinding, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1},
      {.binding = kDenoisedBinding, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1},
      {.binding = kGlowBinding, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1},
      {.binding = kStarBinding, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1},
  };
  const VkDevice dev = device.context().getDevice();
  if(std::string error = m_splat.init(dev, "local exposure's grid", bindings, sizeof(shaderio::LocalExposurePush),
                                      local_exposure_slang, {}, "localExposureSplat");
     !error.empty())
    return error;
  return m_blur.init(dev, "local exposure's blur", bindings, sizeof(shaderio::LocalExposurePush), local_exposure_slang,
                     {}, "localExposureBlur");
}

void LocalExposurePass::deinit() {
  release();
  m_extent = {};
  m_splat.deinit();
  m_blur.deinit();
  m_alloc  = nullptr;
  m_device = nullptr;
}

void LocalExposurePass::release() {
  if(!m_alloc)
    return;
  m_alloc->destroyBuffer(m_grid);
  m_alloc->destroyBuffer(m_regions);
}

bool LocalExposurePass::ensure(VkExtent2D extent) {
  if(sameSize(extent, m_extent))
    return m_regions.buffer != VK_NULL_HANDLE;
  if(m_regions.buffer || m_grid.buffer) {
    vkQueueWaitIdle(m_device->queue().queue);  // earlier frames may still read them
    release();
  }
  m_extent               = extent;
  const VkExtent2D cells = cellsOf(extent);
  const VkDeviceSize bytes = VkDeviceSize(cells.width) * cells.height * shaderio::kLocalExposureBins * sizeof(glm::vec2);
  constexpr VkBufferUsageFlags2 kUsage = VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT;
  VkResult r = m_alloc->createBuffer(m_grid, bytes, kUsage);
  if(r == VK_SUCCESS)
    r = m_alloc->createBuffer(m_regions, bytes, kUsage);
  if(r != VK_SUCCESS) {
    LOGE("Renderer: local exposure's grid for %u x %u could not be made (%s); the picture is developed without it\n",
         extent.width, extent.height, string_VkResult(r));
    release();
    return false;
  }
  return true;
}

void LocalExposurePass::record(VkCommandBuffer cmd, const Inputs& in) const {
  const VkWriteDescriptorSet writes[] = {
      sampledImage(kLightBinding, &in.still),
      sampledImage(kDenoisedBinding, &in.denoised),
      sampledImage(kGlowBinding, &in.glow),
      sampledImage(kStarBinding, &in.star),
  };
  const shaderio::LocalExposurePush push{
      .grid       = m_grid.address,
      .regions    = m_regions.address,
      .size       = glm::uvec2(in.extent.width, in.extent.height),
      .exposure   = in.exposure,
      .lightShare = in.lightShare,
      .bloom      = in.bloom,
      .bloomStar  = in.bloomStar,
  };
  // the splat: a workgroup a cell
  const VkExtent2D cells = cellsOf(in.extent);
  m_splat.dispatch(cmd, writes, &push, cells, 1);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  // the blur: a thread a cell's bin
  m_blur.dispatch(cmd, writes, &push, {cells.width * cells.height * uint32_t(shaderio::kLocalExposureBins), 1},
                  uint32_t(shaderio::kLocalExposureBlurGroup));
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}

}  // namespace fv::render
