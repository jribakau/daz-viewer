#include "engine/render/rain_pass.hpp"

#include "engine/render/device.hpp"
#include "engine/render/images.hpp"
#include "engine/render/picture.hpp"
#include "engine/render/rain_cells.hpp"
#include "engine/render/scene_textures.hpp"
#include "engine/render/shaders/rain.h"
#include "engine/render/shaders/rain_io.h"
#include "engine/render/shaders/shader_io.h"
#include "engine/scene/math.hpp"

#include "rain.slang.h"  // its SPIR-V, compiled from Slang at build time

#include <nvutils/logger.hpp>
#include <nvvk/barriers.hpp>
#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <span>
#include <utility>

namespace fv::render {

namespace {
static_assert(offsetof(shaderio::RainFrame, cells) == 176, "RainFrame's layout is the shader's");
static_assert(sizeof(shaderio::RainFrame) == 248, "RainFrame's layout is the shader's");
static_assert(sizeof(shaderio::RainStreak) == 64, "RainStreak's layout is the shader's");
static_assert(sizeof(shaderio::RainPush) == 24, "RainPush's layout is the shader's");

constexpr uint32_t kTlasBinding        = 0;
constexpr uint32_t kEnvironmentBinding = 1;
constexpr uint32_t kOverlayBinding     = 2;
constexpr uint32_t kLightBinding       = 3;
constexpr uint32_t kDenoisedBinding    = 4;
constexpr uint32_t kCompositeBinding   = 5;
constexpr VkFormat kOverlayFormat      = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat kCompositeFormat    = VK_FORMAT_R32G32B32A32_SFLOAT;  // as the light, which the develop pass takes
constexpr VkBufferUsageFlags2 kBufferUsage =
    VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT;
// vkCmdUpdateBuffer's most a call, bytes (Vulkan's): the cells go up in pieces of it
constexpr size_t kMostUpdate = 65536;
// the shelter map's rays: a square of its texels a dispatch's group, as rain.slang's numthreads
constexpr uint32_t kShelterGroup = 16;
// the drops' seed (the old renderer's 1: the same rain each run)
constexpr uint32_t kRainSeed = 1;
// the draw: six corners a drop
constexpr uint32_t kStreakCorners = 6;
// once it stops raining, its images are let go this many frames on: by then neither a frame in flight nor a
// capture of the last picture (copied in the next frame's commands) reads them
constexpr uint32_t kReleaseAfterFrames = 2;

VkDescriptorSetLayoutBinding binding(uint32_t index, VkDescriptorType type) {
  return {.binding = index, .descriptorType = type, .descriptorCount = 1};
}

// `bytes` of `data` into `buffer` from its start, in pieces vkCmdUpdateBuffer takes
void update(VkCommandBuffer cmd, VkBuffer buffer, const void* data, size_t bytes) {
  const auto* from = static_cast<const std::byte*>(data);
  for(size_t at = 0; at < bytes; at += kMostUpdate)
    vkCmdUpdateBuffer(cmd, buffer, at, std::min(kMostUpdate, bytes - at), from + at);
}
}  // namespace

std::string RainPass::init(Device& device) {
  m_device                                  = &device;
  m_alloc                                   = &device.allocator();
  const VkDevice                     vk     = device.context().getDevice();
  const auto                         code   = std::span<const uint32_t>(rain_slang);
  constexpr uint32_t                 push   = sizeof(shaderio::RainPush);
  const VkDescriptorSetLayoutBinding tlas[] = {binding(kTlasBinding, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)};
  const VkDescriptorSetLayoutBinding environment[] = {binding(kEnvironmentBinding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)};
  const VkDescriptorSetLayoutBinding compose[] = {binding(kOverlayBinding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
                                                  binding(kLightBinding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
                                                  binding(kDenoisedBinding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
                                                  binding(kCompositeBinding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)};
  if(VkResult r = makeTextureSetLayout(vk, m_textureLayout);
     r != VK_SUCCESS || (r = makeTextureSet(vk, m_textureLayout, 0, m_noTexturePool, m_noTextures)) != VK_SUCCESS)
    return std::format("The rain's textures' set could not be made ({}).", string_VkResult(r));
  const VkDescriptorSetLayout textures[] = {m_textureLayout};
  std::string                 error = m_shelter.init(vk, "rain's shelter map", tlas, push, code, {}, "rainShelter");
  if(error.empty())
    error = m_depth.init(vk, "rain's depth", tlas, push, code, textures, "rainDepth");
  if(error.empty())
    error = m_light.init(vk, "rain's light", environment, push, code, {}, "rainLight");
  if(error.empty())
    error = m_cull.init(vk, "rain's drops", {}, push, code, {}, "rainCull");
  if(error.empty())
    error = m_splash.init(vk, "rain's splashes", {}, push, code, {}, "rainSplash");
  if(error.empty())
    error = m_compose.init(vk, "rain's compose", compose, push, code, {}, "rainCompose");
  if(error.empty())
    error = makeDrawPipeline();
  if(error.empty()) {
    VkResult r = m_alloc->createBuffer(m_frame, sizeof(shaderio::RainFrame), kBufferUsage);
    if(r == VK_SUCCESS)
      r = m_alloc->createBuffer(m_cells, kMostCells * sizeof(glm::ivec4), kBufferUsage);
    if(r == VK_SUCCESS)
      r = m_alloc->createBuffer(m_lightTable,
                                size_t(shaderio::kRainLightWidth * shaderio::kRainLightHeight) * sizeof(glm::vec4), kBufferUsage);
    if(r == VK_SUCCESS)
      r = m_alloc->createBuffer(m_shelterMap, size_t(shaderio::kRainShelterSize * shaderio::kRainShelterSize) * sizeof(float),
                                kBufferUsage);
    if(r == VK_SUCCESS)
      r = m_alloc->createBuffer(m_drawArgs, sizeof(VkDrawIndirectCommand), kBufferUsage | VK_BUFFER_USAGE_2_INDIRECT_BUFFER_BIT);
    if(r != VK_SUCCESS)
      error = std::format("The rain's buffers could not be made ({}).", string_VkResult(r));
  }
  if(!error.empty())
    deinit();
  return error;
}

std::string RainPass::makeDrawPipeline() {
  const VkDevice                   vk = m_device->context().getDevice();
  const VkPushConstantRange        range{.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                         .size       = sizeof(shaderio::RainPush)};
  const VkPipelineLayoutCreateInfo layoutInfo{.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                              .pushConstantRangeCount = 1,
                                              .pPushConstantRanges    = &range};
  if(const VkResult r = vkCreatePipelineLayout(vk, &layoutInfo, nullptr, &m_drawLayout); r != VK_SUCCESS)
    return std::format("The rain's draw could not be laid out ({}).", string_VkResult(r));
  const VkShaderModuleCreateInfo moduleInfo{
      .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(rain_slang), .pCode = rain_slang};
  const VkPipelineShaderStageCreateInfo stages[] = {
      {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .pNext = &moduleInfo, .stage = VK_SHADER_STAGE_VERTEX_BIT, .pName = "rainVertex"},
      {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .pNext = &moduleInfo, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .pName = "rainFragment"},
  };
  const VkPipelineVertexInputStateCreateInfo vertexInput{.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  const VkPipelineInputAssemblyStateCreateInfo assembly{.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
  const VkPipelineViewportStateCreateInfo viewport{
      .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
  const VkPipelineRasterizationStateCreateInfo raster{.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                      .polygonMode = VK_POLYGON_MODE_FILL,
                                                      .cullMode    = VK_CULL_MODE_NONE,
                                                      .frontFace   = VK_FRONT_FACE_COUNTER_CLOCKWISE,
                                                      .lineWidth   = 1.0f};
  const VkPipelineMultisampleStateCreateInfo multisample{.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                                         .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
  // the streaks over one another, premultiplied: a drop's light over what it covers, its coverage over theirs
  const VkPipelineColorBlendAttachmentState blend{.blendEnable         = VK_TRUE,
                                                  .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
                                                  .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                                                  .colorBlendOp        = VK_BLEND_OP_ADD,
                                                  .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
                                                  .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
                                                  .alphaBlendOp        = VK_BLEND_OP_ADD,
                                                  .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT
                                                                    | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT};
  const VkPipelineColorBlendStateCreateInfo colorBlend{
      .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &blend};
  const VkDynamicState                   dynamic[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  const VkPipelineDynamicStateCreateInfo dynamicState{.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                                      .dynamicStateCount = uint32_t(std::size(dynamic)),
                                                      .pDynamicStates    = dynamic};
  const VkPipelineRenderingCreateInfo    rendering{.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                                   .colorAttachmentCount    = 1,
                                                   .pColorAttachmentFormats = &kOverlayFormat};
  const VkGraphicsPipelineCreateInfo     info{.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                                              .pNext               = &rendering,
                                              .stageCount          = uint32_t(std::size(stages)),
                                              .pStages             = stages,
                                              .pVertexInputState   = &vertexInput,
                                              .pInputAssemblyState = &assembly,
                                              .pViewportState      = &viewport,
                                              .pRasterizationState = &raster,
                                              .pMultisampleState   = &multisample,
                                              .pColorBlendState    = &colorBlend,
                                              .pDynamicState       = &dynamicState,
                                              .layout              = m_drawLayout};
  if(const VkResult r = vkCreateGraphicsPipelines(vk, VK_NULL_HANDLE, 1, &info, nullptr, &m_draw); r != VK_SUCCESS)
    return std::format("The rain's draw could not be made ({}).", string_VkResult(r));
  return {};
}

void RainPass::deinit() {
  if(!m_device)
    return;
  const VkDevice vk = m_device->context().getDevice();
  releaseImages();
  for(nvvk::Buffer* buffer : {&m_frame, &m_cells, &m_lightTable, &m_shelterMap, &m_streaks, &m_drawArgs})
    m_alloc->destroyBuffer(*buffer);
  for(ComputePipeline* pipeline : {&m_shelter, &m_depth, &m_light, &m_cull, &m_splash, &m_compose})
    pipeline->deinit();
  vkDestroyPipeline(vk, m_draw, nullptr);
  vkDestroyPipelineLayout(vk, m_drawLayout, nullptr);
  vkDestroyDescriptorPool(vk, m_noTexturePool, nullptr);
  vkDestroyDescriptorSetLayout(vk, m_textureLayout, nullptr);
  m_draw          = VK_NULL_HANDLE;
  m_drawLayout    = VK_NULL_HANDLE;
  m_noTexturePool = VK_NULL_HANDLE;
  m_noTextures    = VK_NULL_HANDLE;
  m_textureLayout = VK_NULL_HANDLE;
  m_device        = nullptr;
  m_alloc         = nullptr;
}

uint64_t RainPass::imageBytes(VkExtent2D extent) {
  return render::imageBytes(kOverlayFormat, extent) + render::imageBytes(kCompositeFormat, extent)
         + uint64_t(extent.width) * extent.height * sizeof(float) + shaderio::kRainMostStreaks * sizeof(shaderio::RainStreak);
}

void RainPass::releaseImages() {
  if(!m_alloc)
    return;
  m_depthKept = false;
  m_alloc->destroyImage(m_overlay);
  m_alloc->destroyImage(m_composite);
  m_alloc->destroyBuffer(m_depthBuffer);
  m_alloc->destroyBuffer(m_streaks);
  m_imageExtent = {};
}

bool RainPass::ensureImages(VkExtent2D extent) {
  if(m_composite.image && sameSize(extent, m_imageExtent))
    return true;
  vkQueueWaitIdle(m_device->queue().queue);  // earlier frames may still read the old ones
  releaseImages();
  VkResult r =
      makeImage(*m_alloc, m_overlay, kOverlayFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT, extent);
  if(r == VK_SUCCESS)
    r = makeImage(*m_alloc, m_composite, kCompositeFormat,
                  VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, extent);
  if(r == VK_SUCCESS)
    r = m_alloc->createBuffer(m_depthBuffer, VkDeviceSize(extent.width) * extent.height * sizeof(float), kBufferUsage);
  if(r == VK_SUCCESS)
    r = m_alloc->createBuffer(m_streaks, shaderio::kRainMostStreaks * sizeof(shaderio::RainStreak), kBufferUsage);
  if(r != VK_SUCCESS) {
    LOGE("Rain: its %u x %u images could not be made (%s): the rain isn't drawn\n", extent.width, extent.height,
         string_VkResult(r));
    releaseImages();
    return false;
  }
  m_imageExtent = extent;
  m_imagesFresh = true;
  m_depthKept   = false;
  return true;
}

RainNow RainPass::prepare(VkCommandBuffer cmd, const Frame& frame) {
  m_prepared              = false;
  const scene::Rain& rain = frame.surroundings->rain;
  m_rate                  = rain.rate();
  m_falling               = rain.falling;
  if(!active() || frame.extent.width == 0 || frame.extent.height == 0) {
    m_lastFrame = {};
    m_depthKept = false;
    // what it held at the light's size, let go once nothing reads it
    if(m_composite.image && ++m_framesOff >= kReleaseAfterFrames) {
      vkQueueWaitIdle(m_device->queue().queue);
      releaseImages();
    }
    return {};
  }
  m_framesOff = 0;
  // the clock: real time while the drops fall, a long stall counting as a short frame
  if(m_falling && m_lastFrame != std::chrono::steady_clock::time_point{}) {
    const float seconds = std::min(std::chrono::duration<float>(frame.now - m_lastFrame).count(), kLongestFrame);
    m_time              = std::fmod(m_time + std::max(seconds, 0.0f), kClockWrap);
  }
  m_lastFrame = frame.now;

  // the wind from where the clouds' blows from, an azimuth as the sun's (+z at 0, +x at 90)
  const float from = frame.surroundings->sky.clouds.driftFromDeg * scene::kDegree;
  const glm::vec2 wind = -glm::vec2(std::sin(from), std::cos(from)) * std::clamp(rain.windMs, 0.0f, scene::Rain::kMostWindMs);
  const glm::vec2               shear = shaderio::rainShear(wind);
  const glm::vec3               eye   = frame.ray.eye;
  const std::vector<glm::ivec4> cells = rainCells(frame.ray, shear, kCellSize, kReach, kMostCells);
  const float perCell = shaderio::rainDropsPerCubicMetre(m_rate, shaderio::kRainMinDiameter) * kCellSize * kCellSize * kCellSize;
  m_slots     = uint32_t(std::clamp(std::ceil(perCell), 1.0f, float(kMostSlots)));
  m_cellCount = uint32_t(cells.size());
  const float splashes =
      shaderio::rainImpactRate(m_rate) * shaderio::kRainSplashLife * shaderio::kRainSplashCell * shaderio::kRainSplashCell;
  m_splashSlots = uint32_t(std::clamp(std::ceil(splashes), 1.0f, float(kMostSplashSlots)));
  // the shelter map's middle on whole texels, so it doesn't shimmer as the camera moves
  const float     texel  = shaderio::kRainShelterExtent / float(shaderio::kRainShelterSize);
  const glm::vec2 ground = glm::vec2(eye.x - shear.x * eye.y, eye.z - shear.y * eye.y);
  const float     focal  = 0.5f * float(frame.extent.height) / std::max(glm::length(frame.ray.up), 1e-6f);

  shaderio::RainFrame& rf = m_rf;
  rf                      = {};
  rf.eye                  = glm::vec4(eye, m_time);
  rf.forward              = glm::vec4(frame.ray.forward, 0.0f);
  rf.right                = glm::vec4(frame.ray.right, 0.0f);
  rf.up                   = glm::vec4(frame.ray.up, 0.0f);
  rf.shear                = shear;
  rf.wind                 = wind;
  rf.viewport             = glm::vec2(float(frame.extent.width), float(frame.extent.height));
  rf.shelterCentre        = glm::floor(ground / texel) * texel;
  rf.splashCentre         = ground;
  rf.cellSize             = kCellSize;
  rf.chance               = std::min(perCell / float(m_slots), 1.0f);
  rf.shutter              = scene::Rain::kShutterS;
  rf.slotCount            = m_slots;
  rf.rate                 = m_rate;
  rf.seed                 = kRainSeed;
  rf.focal                = focal;
  rf.shelterTop           = eye.y + kShelterAbove;
  rf.minDistance          = kMinDistance;
  rf.maxDistance          = kReach;
  rf.minCoverage          = kMinCoverage;
  rf.splashChance         = std::min(splashes / float(m_splashSlots), 1.0f);
  rf.splashSlots          = m_splashSlots;
  rf.groundHeight         = frame.ground ? frame.groundHeight : shaderio::kRainShelterOpen;
  rf.splashReach          = kSplashReach;
  rf.lightScale           = 1.0f;
  rf.cellCount            = m_cellCount;
  rf.cells                = m_cells.address;
  rf.light                = m_lightTable.address;
  rf.shelter              = m_shelterMap.address;
  rf.drawArgs             = m_drawArgs.address;

  // the frames before's readers of the frame, the cells and the map; and this frame's TLAS's build
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT
                             | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
  update(cmd, m_frame.buffer, &rf, sizeof(rf));
  if(!cells.empty())
    update(cmd, m_cells.buffer, cells.data(), cells.size() * sizeof(glm::ivec4));
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  // the shelter map: traced, or open everywhere without a scene to trace
  m_extent = frame.extent;
  m_tlas   = frame.tlas;
  if(frame.hasScene && frame.tlas != VK_NULL_HANDLE) {
    const VkWriteDescriptorSetAccelerationStructureKHR tlasWrite{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
                                                                 .accelerationStructureCount = 1,
                                                                 .pAccelerationStructures    = &frame.tlas};
    const VkWriteDescriptorSet writes[] = {{.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                            .pNext           = &tlasWrite,
                                            .dstBinding      = kTlasBinding,
                                            .descriptorCount = 1,
                                            .descriptorType  = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR}};
    const shaderio::RainPush   push{.frame  = m_frame.address,
                                    .width  = uint32_t(shaderio::kRainShelterSize),
                                    .height = uint32_t(shaderio::kRainShelterSize)};
    m_shelter.dispatch(cmd, writes, &push, {uint32_t(shaderio::kRainShelterSize), uint32_t(shaderio::kRainShelterSize)}, kShelterGroup);
  } else {
    float    open = shaderio::kRainShelterOpen;
    uint32_t bits;
    std::memcpy(&bits, &open, sizeof(bits));
    vkCmdFillBuffer(cmd, m_shelterMap.buffer, 0, VK_WHOLE_SIZE, bits);
  }
  // read by the path tracer (where it rains on what) and the drops
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  m_prepared = true;
  return {.time = m_time, .shear = shear, .shelterCentre = rf.shelterCentre, .shelter = m_shelterMap.address};
}

VkImageView RainPass::compose(VkCommandBuffer cmd, const Compose& in) {
  if(!m_prepared || m_tlas == VK_NULL_HANDLE || !ensureImages(m_extent))
    return VK_NULL_HANDLE;
  m_rf.streaks    = m_streaks.address;
  m_rf.depth      = m_depthBuffer.address;
  m_rf.parts      = in.parts;
  m_rf.materials  = in.materials;
  m_rf.pathFrame  = in.pathFrame;
  m_rf.lightScale = in.lightScale;
  // the frame read by the shelter's pass, and the images and buffers by the frames before (the develop pass
  // and a capture's copy the light, the draw the depth)
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  if(std::exchange(m_imagesFresh, false))
    for(const nvvk::Image* image : {&m_overlay, &m_composite})
      nvvk::cmdImageMemoryBarrier(cmd, {.image         = image->image,
                                        .oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED,
                                        .newLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                        .srcStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                        .dstStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                        .srcAccessMask = VK_ACCESS_2_NONE,
                                        .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT});
  update(cmd, m_frame.buffer, &m_rf, sizeof(m_rf));
  // the draw: six corners a drop, none counted yet
  const VkDrawIndirectCommand none{.vertexCount = kStreakCorners, .instanceCount = 0, .firstVertex = 0, .firstInstance = 0};
  vkCmdUpdateBuffer(cmd, m_drawArgs.buffer, 0, sizeof(none), &none);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

  const shaderio::RainPush push{.frame = m_frame.address, .width = m_extent.width, .height = m_extent.height, .lightShare = in.lightShare};
  // the depth of what the camera sees, the light table, then the drops and the splashes' droplets
  const VkWriteDescriptorSetAccelerationStructureKHR tlasWrite{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
                                                               .accelerationStructureCount = 1,
                                                               .pAccelerationStructures    = &m_tlas};
  const VkWriteDescriptorSet tlas[]     = {{.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                            .pNext           = &tlasWrite,
                                            .dstBinding      = kTlasBinding,
                                            .descriptorCount = 1,
                                            .descriptorType  = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR}};
  const VkDescriptorSet      textures[] = {in.textures ? in.textures : m_noTextures};
  // traced once a still (its frames after the first see as it did), a band of rows a dispatch as a large
  // picture's samples are (kMostDispatchPixels)
  if(!in.sameView || !m_depthKept || m_depthTlas != m_tlas) {
    const uint32_t rows = bandRows(m_extent);
    for(uint32_t first = 0; first < m_extent.height; first += rows) {
      shaderio::RainPush band = push;
      band.firstRow           = first;
      m_depth.dispatch(cmd, tlas, &band, {m_extent.width, std::min(rows, m_extent.height - first)}, kShelterGroup, textures);
    }
    m_depthKept = true;
    m_depthTlas = m_tlas;
  }
  const VkWriteDescriptorSet environment[] = {sampledImage(kEnvironmentBinding, &in.environment)};
  constexpr uint32_t         kTexels       = uint32_t(shaderio::kRainLightWidth * shaderio::kRainLightHeight);
  m_light.dispatch(cmd, environment, &push, {kTexels * shaderio::kRainLightGroup, 1}, shaderio::kRainLightGroup);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  if(m_cellCount > 0)
    m_cull.dispatch(cmd, {}, &push, {m_slots, m_cellCount * shaderio::kRainCullGroup}, shaderio::kRainCullGroup);
  const auto splashCells = uint32_t(shaderio::kRainSplashCells * shaderio::kRainSplashCells);
  m_splash.dispatch(cmd, {}, &push, {m_splashSlots, splashCells * shaderio::kRainCullGroup}, shaderio::kRainCullGroup);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                         VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);

  // the streaks into the overlay, cleared first
  VkClearValue clear{};
  clear.color = {{0.0f, 0.0f, 0.0f, 0.0f}};
  const VkRenderingAttachmentInfo color{.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                        .imageView   = m_overlay.descriptor.imageView,
                                        .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                                        .loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                        .storeOp     = VK_ATTACHMENT_STORE_OP_STORE,
                                        .clearValue  = clear};
  const VkRenderingInfo           rendering{.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                            .renderArea           = {{0, 0}, m_extent},
                                            .layerCount           = 1,
                                            .colorAttachmentCount = 1,
                                            .pColorAttachments    = &color};
  vkCmdBeginRendering(cmd, &rendering);
  const VkViewport viewport{0.0f, 0.0f, float(m_extent.width), float(m_extent.height), 0.0f, 1.0f};
  const VkRect2D   scissor{{0, 0}, m_extent};
  vkCmdSetViewport(cmd, 0, 1, &viewport);
  vkCmdSetScissor(cmd, 0, 1, &scissor);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_draw);
  vkCmdPushConstants(cmd, m_drawLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
  vkCmdDrawIndirect(cmd, m_drawArgs.buffer, 0, 1, sizeof(VkDrawIndirectCommand));
  vkCmdEndRendering(cmd);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);

  // the light with the overlay over it
  const auto general = [](VkImageView view) {
    return VkDescriptorImageInfo{.imageView = view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  };
  const VkDescriptorImageInfo overlay   = general(m_overlay.descriptor.imageView);
  const VkDescriptorImageInfo light     = general(in.light);
  const VkDescriptorImageInfo denoised  = general(in.denoised ? in.denoised : in.light);
  const VkDescriptorImageInfo composite = general(m_composite.descriptor.imageView);
  const VkWriteDescriptorSet compose[] = {storageImage(kOverlayBinding, &overlay), storageImage(kLightBinding, &light),
                                          storageImage(kDenoisedBinding, &denoised), storageImage(kCompositeBinding, &composite)};
  m_compose.dispatch(cmd, compose, &push, m_extent, kShelterGroup);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
  return m_composite.descriptor.imageView;
}

}  // namespace fv::render
