#include "engine/render/sky_tables.hpp"

#include "engine/render/images.hpp"
#include "engine/render/sky_images.hpp"

#include "sky_bruneton_precompute.slang.h"  // the passes' SPIR-V, compiled from Slang at build time

#include <nvvk/barriers.hpp>

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <cstring>
#include <format>
#include <vector>

namespace fv::render {

namespace {
using B = ::shaderio::SkyBrunetonPrecomputeBindings;

// Every table is RGBA32F: the scattering tables hold values whose size varies by orders across them
constexpr VkFormat   kFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
constexpr VkExtent3D kTransmittanceExtent{TRANSMITTANCE_TEXTURE_WIDTH, TRANSMITTANCE_TEXTURE_HEIGHT, 1};
constexpr VkExtent3D kIrradianceExtent{IRRADIANCE_TEXTURE_WIDTH, IRRADIANCE_TEXTURE_HEIGHT, 1};
constexpr VkExtent3D kScatteringExtent{SCATTERING_TEXTURE_WIDTH, SCATTERING_TEXTURE_HEIGHT, SCATTERING_TEXTURE_DEPTH};
// the entry points of sky_bruneton_precompute.slang, in Pass's order
constexpr const char* kEntries[] = {"Transmittance",     "DirectIrradiance",   "SingleScattering",
                                    "ScatteringDensity", "IndirectIrradiance", "MultipleScattering"};
static_assert(sizeof(::shaderio::SkyAtmosphereParameters) % 4 == 0 && sizeof(::shaderio::SkyAtmosphereParameters) <= 65536,
              "vkCmdUpdateBuffer's limits");
}  // namespace

std::string SkyTables::init(VkDevice device, nvvk::ResourceAllocator& alloc) {
  m_device                                           = device;
  m_alloc                                            = &alloc;
  std::vector<VkDescriptorSetLayoutBinding> bindings = {
      {.binding = B::eBrunetonParams, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .descriptorCount = 1}};
  for(uint32_t b = B::eOutTransmittance; b <= B::eOutDeltaMultiple; ++b)
    bindings.push_back({.binding = b, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1});
  for(uint32_t b = B::eInTransmittance; b <= B::eInScatteringDensity; ++b)
    bindings.push_back({.binding = b, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1});
  for(uint32_t pass = 0; pass < PassCount; ++pass)
    if(std::string error = m_passes[pass].init(device, std::format("sky's {} table", kEntries[pass]), bindings,
                                               sizeof(::shaderio::SkyBrunetonPushConstant),
                                               sky_bruneton_precompute_slang, {}, kEntries[pass]);
       !error.empty())
      return error;
  if(const VkResult r = sky::makeSampler(device, false, false, m_sampler); r != VK_SUCCESS)
    return std::format("The sky's tables' sampler could not be made ({}).", string_VkResult(r));
  return {};
}

std::string SkyTables::create() {
  if(m_created)
    return {};
  const auto make = [this](nvvk::Image& image, VkExtent3D extent) {
    const VkResult r         = sky::makeImage(*m_alloc, image, extent, kFormat);
    image.descriptor.sampler = m_sampler;
    return r;
  };
  // what was made before one failed goes with it: a later try makes them all again
  const auto failed = [this](std::string error) {
    release();
    return error;
  };
  for(auto [image, extent] : {std::pair(&m_transmittance, kTransmittanceExtent), std::pair(&m_irradiance, kIrradianceExtent),
                              std::pair(&m_scattering, kScatteringExtent), std::pair(&m_singleMie, kScatteringExtent),
                              std::pair(&m_deltaIrradiance, kIrradianceExtent), std::pair(&m_deltaRayleigh, kScatteringExtent),
                              std::pair(&m_deltaMie, kScatteringExtent), std::pair(&m_deltaScatteringDensity, kScatteringExtent),
                              std::pair(&m_deltaMultiple, kScatteringExtent)})
    if(const VkResult r = make(*image, extent); r != VK_SUCCESS)
      return failed(std::format("the sky's tables don't fit in GPU memory ({})", string_VkResult(r)));
  if(const VkResult r = m_alloc->createBuffer(m_parameters, sizeof(::shaderio::SkyAtmosphereParameters),
                                              VK_BUFFER_USAGE_2_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT);
     r != VK_SUCCESS)
    return failed(std::format("the sky's atmosphere couldn't be put on the GPU ({})", string_VkResult(r)));
  m_created = true;
  m_quality = {};
  return {};
}

bool SkyTables::hold(const ::shaderio::SkyAtmosphereParameters& parameters, atmosphere::Quality quality) const {
  return m_created && m_quality.atLeast(quality) && std::memcmp(&parameters, &m_held, sizeof(parameters)) == 0;
}

void SkyTables::dispatch(VkCommandBuffer cmd, Pass pass, uint32_t width, uint32_t height, int order, int densitySamples, bool layers) const {
  const auto info = [](const nvvk::Image& image) {
    return VkDescriptorImageInfo{.sampler     = image.descriptor.sampler,
                                 .imageView   = image.descriptor.imageView,
                                 .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  };
  const VkDescriptorBufferInfo params = parameters();
  const VkDescriptorImageInfo  out[]  = {info(m_transmittance), info(m_deltaIrradiance),
                                         info(m_irradiance),    info(m_deltaRayleigh),
                                         info(m_deltaMie),      info(m_scattering),
                                         info(m_singleMie),     info(m_deltaScatteringDensity),
                                         info(m_deltaMultiple)};
  const VkDescriptorImageInfo  in[] = {info(m_transmittance), info(m_deltaIrradiance), info(m_deltaRayleigh),
                                       info(m_deltaMie),      info(m_deltaMultiple),   info(m_deltaScatteringDensity)};
  std::vector<VkWriteDescriptorSet> writes = {{.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                               .dstBinding      = B::eBrunetonParams,
                                               .descriptorCount = 1,
                                               .descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                               .pBufferInfo     = &params}};
  for(uint32_t i = 0; i < std::size(out); ++i)
    writes.push_back(storageImage(B::eOutTransmittance + i, &out[i]));
  for(uint32_t i = 0; i < std::size(in); ++i)
    writes.push_back(sampledImage(B::eInTransmittance + i, &in[i]));
  const VkExtent2D extent{width, height};
  for(int layer = 0; layer < (layers ? SCATTERING_TEXTURE_DEPTH : 1); ++layer) {
    const ::shaderio::SkyBrunetonPushConstant push{.layer = layer, .scatteringOrder = order, .densitySamples = densitySamples};
    m_passes[pass].dispatch(cmd, writes, &push, extent, SKY_BRUNETON_WORKGROUP_SIZE);
  }
  sky::computeBarrier(cmd);  // each pass reads what the one before wrote: the chain is the algorithm
}

void SkyTables::record(VkCommandBuffer cmd, const ::shaderio::SkyAtmosphereParameters& parameters, atmosphere::Quality quality) {
  if(!m_created)
    return;
  // the frames in flight may still read the tables and the parameters: everything before waits
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_NONE,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  vkCmdUpdateBuffer(cmd, m_parameters.buffer, 0, sizeof(parameters), &parameters);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
  // every build writes each table whole: what they held may go (UNDEFINED discards it), but only once
  // every read of them before is done (the transition's own first scope: an inferred one has none)
  for(const nvvk::Image* image : {&m_transmittance, &m_irradiance, &m_scattering, &m_singleMie, &m_deltaIrradiance,
                                  &m_deltaRayleigh, &m_deltaMie, &m_deltaScatteringDensity, &m_deltaMultiple})
    nvvk::cmdImageMemoryBarrier(cmd, {.image         = image->image,
                                      .oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED,
                                      .newLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                      .srcStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                      .srcAccessMask = VK_ACCESS_2_NONE});
  const int samples = quality.densitySamples;
  dispatch(cmd, Transmittance, TRANSMITTANCE_TEXTURE_WIDTH, TRANSMITTANCE_TEXTURE_HEIGHT, 0, samples, false);
  dispatch(cmd, DirectIrradiance, IRRADIANCE_TEXTURE_WIDTH, IRRADIANCE_TEXTURE_HEIGHT, 0, samples, false);
  dispatch(cmd, SingleScattering, SCATTERING_TEXTURE_WIDTH, SCATTERING_TEXTURE_HEIGHT, 1, samples, true);
  for(int order = 2; order <= quality.scatteringOrders; ++order) {
    dispatch(cmd, ScatteringDensity, SCATTERING_TEXTURE_WIDTH, SCATTERING_TEXTURE_HEIGHT, order, samples, true);
    dispatch(cmd, IndirectIrradiance, IRRADIANCE_TEXTURE_WIDTH, IRRADIANCE_TEXTURE_HEIGHT, order - 1, samples, false);
    dispatch(cmd, MultipleScattering, SCATTERING_TEXTURE_WIDTH, SCATTERING_TEXTURE_HEIGHT, order, samples, true);
  }
  m_held    = parameters;
  m_quality = quality;
}

void SkyTables::release() {
  for(nvvk::Image* image : {&m_transmittance, &m_irradiance, &m_scattering, &m_singleMie, &m_deltaIrradiance,
                            &m_deltaRayleigh, &m_deltaMie, &m_deltaScatteringDensity, &m_deltaMultiple})
    m_alloc->destroyImage(*image);
  m_alloc->destroyBuffer(m_parameters);
  m_created = false;
}

void SkyTables::deinit() {
  for(ComputePipeline& pass : m_passes)
    pass.deinit();
  if(m_alloc)
    release();
  if(m_sampler)
    vkDestroySampler(m_device, m_sampler, nullptr);
  m_sampler = VK_NULL_HANDLE;
  m_created = false;
  m_alloc   = nullptr;
  m_device  = VK_NULL_HANDLE;
}

}  // namespace fv::render
