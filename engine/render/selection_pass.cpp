#include "engine/render/selection_pass.hpp"

#include "engine/render/device.hpp"
#include "engine/render/gpu_scene.hpp"
#include "engine/render/images.hpp"
#include "engine/render/scene_textures.hpp"
#include "engine/render/shaders/camera_ray.h"
#include "engine/render/shaders/ground.h"
#include "engine/render/shaders/shader_io.h"

#include "selection.slang.h"  // the pass's SPIR-V, compiled from Slang at build time

#include <nvutils/logger.hpp>
#include <nvvk/barriers.hpp>
#include <nvvk/resource_allocator.hpp>

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <cstring>
#include <format>
#include <limits>
#include <utility>

namespace fv::render {

namespace {
constexpr uint32_t kGroupSize     = 16;  // selection.slang's numthreads for ids and outline, in x and y
constexpr uint32_t kPickGroupSize = 1;   // and for pick: one ray

constexpr uint32_t kTlasBinding    = 0;
constexpr uint32_t kIdsBinding     = 1;
constexpr uint32_t kPictureBinding = 2;

// Each pixel's prop (GpuPart::prop): a whole number, which every GPU stores in an image
constexpr VkFormat kIdFormat = VK_FORMAT_R32_UINT;

static_assert(sizeof(shaderio::GpuPick) == 128);
static_assert(sizeof(shaderio::SelectionPush) == 112);

// The ray frame as the shader takes it, and the scene's tables; none without a scene (the grid's alone)
shaderio::SelectionPush pushOf(const SelectionPass::Inputs& in) {
  return {.eye     = glm::vec4(in.ray.eye, 1.0f),
          .forward = glm::vec4(in.ray.forward, 0.0f),
          .right   = glm::vec4(in.ray.right, 0.0f),
          .up      = glm::vec4(in.ray.up, 0.0f),
          .parts = in.scene ? in.scene->partTable() : 0,  // none for the grid alone, or an outline over a picture held
          .materials = in.scene ? in.scene->materials() : 0,
          .pick      = 0,
          .size      = glm::uvec2(in.extent.width, in.extent.height),
          .pixel     = glm::uvec2(0),
          .selected  = 0,
          .pad       = 0};
}

// What a pick of the GPU's found of the surface it met
SurfaceSample surfaceOf(const shaderio::GpuPick& found) {
  const shaderio::GpuSurface& s = found.surface;
  return {.normal             = glm::vec3(found.normal),
          .uv                 = found.uv,
          .front              = found.normal.w > 0.0f,
          .baseColor          = glm::vec3(s.baseColor),
          .opacity            = s.baseColor.w,
          .metallic           = s.factors.x,
          .roughness          = s.factors.y,
          .specular           = s.specularColor.w,
          .specularColor      = glm::vec3(s.specularColor),
          .ior                = s.emission.w,
          .specular2          = s.factors.z,
          .specular2Roughness = s.factors.w,
          .emission           = glm::vec3(s.emission)};
}

// The write of the scene's TLAS, which `info` points to
VkWriteDescriptorSet tlasWrite(const VkWriteDescriptorSetAccelerationStructureKHR* info) {
  return {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
          .pNext           = info,
          .dstBinding      = kTlasBinding,
          .descriptorCount = 1,
          .descriptorType  = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR};
}

// A pixel along an axis of `pixels` under `t` across it (0 to 1)
uint32_t pixelAlong(float t, uint32_t pixels) {
  if(pixels == 0 || !(t > 0.0f))
    return 0;  // and NaN
  return std::min(uint32_t(std::min(t, 1.0f) * float(pixels)), pixels - 1);
}
}  // namespace

glm::uvec2 pickPixel(glm::vec2 at, uint32_t width, uint32_t height) {
  return {pixelAlong(at.x, width), pixelAlong(at.y, height)};
}

std::optional<glm::vec4> groundMet(const scene::RayFrame& ray, glm::uvec2 pixel, uint32_t width, uint32_t height, const glm::vec4& ground) {
  const glm::vec3 direction = shaderio::cameraRayDirection(ray.forward, ray.right, ray.up, glm::vec2(pixel) + 0.5f,
                                                           glm::vec2(float(width), float(height)));
  const float     t         = shaderio::groundAlong(ground.x, ray.eye, direction, std::numeric_limits<float>::max());
  if(t < 0.0f)
    return std::nullopt;
  const glm::vec3 at = ray.eye + direction * t;
  if(!(shaderio::groundShare(ground, glm::vec2(at.x, at.z)) > 0.0f))
    return std::nullopt;  // past its fade: the background shows there
  return glm::vec4(at.x, ground.x, at.z, t);
}

std::string SelectionPass::init(Device& device) {
  m_device           = &device;
  const VkDevice dev = device.context().getDevice();
  if(const VkResult r = makeTextureSetLayout(dev, m_textureLayout); r != VK_SUCCESS)
    return std::format("The selection's textures' set could not be made ({}).", string_VkResult(r));
  const auto binding = [](uint32_t index, VkDescriptorType type) {
    return VkDescriptorSetLayoutBinding{.binding = index, .descriptorType = type, .descriptorCount = 1};
  };
  const VkDescriptorSetLayoutBinding pickBindings[] = {binding(kTlasBinding, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)};
  const VkDescriptorSetLayoutBinding idsBindings[] = {binding(kTlasBinding, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR),
                                                      binding(kIdsBinding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)};
  const VkDescriptorSetLayoutBinding outlineBindings[] = {binding(kIdsBinding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
                                                          binding(kPictureBinding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)};
  const auto                         textures          = std::span(&m_textureLayout, 1);
  if(std::string error = m_pick.init(dev, "selection's pick", pickBindings, sizeof(shaderio::SelectionPush),
                                     selection_slang, textures, "pick");
     !error.empty())
    return error;
  if(std::string error =
         m_ids.init(dev, "selection's ids", idsBindings, sizeof(shaderio::SelectionPush), selection_slang, textures, "ids");
     !error.empty())
    return error;
  if(std::string error = m_outline.init(dev, "selection's outline", outlineBindings, sizeof(shaderio::SelectionPush),
                                        selection_slang, {}, "outline");
     !error.empty())
    return error;
  const VkDescriptorSetLayoutBinding gridBindings[] = {binding(kTlasBinding, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR),
                                                       binding(kPictureBinding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)};
  if(std::string error = m_gridPipeline.init(dev, "the ground grid", gridBindings, sizeof(shaderio::SelectionPush),
                                             selection_slang, textures, "grid");
     !error.empty())
    return error;
  const VkDescriptorSetLayoutBinding openBindings[] = {binding(kPictureBinding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)};
  if(std::string error = m_gridOpen.init(dev, "the ground grid over the empty stage", openBindings,
                                         sizeof(shaderio::SelectionPush), selection_slang, {}, "gridOpen");
     !error.empty())
    return error;
  for(GpuTimer* timer : {&m_idsTimer, &m_outlineTimer})
    if(std::string error = timer->init(device); !error.empty())
      return error;
  return {};
}

void SelectionPass::deinit() {
  if(!m_device)
    return;
  nvvk::ResourceAllocator& alloc = m_device->allocator();
  for(InFlight& flight : m_inFlight)
    alloc.destroyBuffer(flight.buffer);
  m_inFlight.clear();
  m_waiting.clear();
  alloc.destroyImage(m_idImage);
  m_idExtent = {};
  m_pick.deinit();
  m_ids.deinit();
  m_outline.deinit();
  m_gridPipeline.deinit();
  m_gridOpen.deinit();
  m_idsTimer.deinit();
  m_outlineTimer.deinit();
  vkDestroyDescriptorSetLayout(m_device->context().getDevice(), m_textureLayout, nullptr);
  m_textureLayout = VK_NULL_HANDLE;
  m_device        = nullptr;
}

void SelectionPass::select(uint32_t prop) {
  if(prop == m_selected)
    return;
  m_selected = prop;
  m_logDue   = prop != 0;
  m_outlineTimer.resetTotal();
}

void SelectionPass::record(VkCommandBuffer cmd, const Inputs& in) {
  m_idsTimer.poll();
  m_outlineTimer.poll();
  if(m_logDue && m_outlineTimer.count() > 0) {
    m_logDue = false;
    LOGI(
        "Selection: prop %u outlined at %u x %u: on the GPU, each pixel's prop traced in %.2f ms when the view changes, "
        "the outline drawn in %.2f ms a frame\n",
        m_selected, in.extent.width, in.extent.height, m_idsTimer.lastMs(), m_outlineTimer.lastMs());
  }
  recordPicks(cmd, in);
  recordGrid(cmd, in);
  recordOutline(cmd, in);
  if(!in.held)  // a picture held is this one: its outline is drawn from what this holds, if it is of it
    m_idsShown = !m_idsStale && sameSize(m_idExtent, in.extent);
}

void SelectionPass::recordGrid(VkCommandBuffer cmd, const Inputs& in) {
  // a picture held has no scene left to hide the grid behind, and isn't the empty stage: none over it
  // until a scene comes
  if(!m_grid || in.held || !in.picture || in.extent.width == 0 || in.extent.height == 0)
    return;
  // the empty stage has no TLAS to hide it: drawn whole
  const bool                                         scene = in.scene && !in.scene->empty() && in.scene->textureSet();
  const shaderio::SelectionPush                      push  = pushOf(in);
  const VkAccelerationStructureKHR                   tlas  = scene ? in.scene->tlas() : VK_NULL_HANDLE;
  const VkWriteDescriptorSetAccelerationStructureKHR tlasInfo{
      .sType                      = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
      .accelerationStructureCount = 1,
      .pAccelerationStructures    = &tlas,
  };
  // the picture, as the develop pass left it and a capture may have copied it, drawn over in place
  nvvk::cmdImageMemoryBarrier(cmd, {.image     = in.picture,
                                    .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                    .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
  const VkDescriptorImageInfo pictureInfo{.imageView = in.pictureView, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  if(scene) {
    const VkWriteDescriptorSet writes[] = {tlasWrite(&tlasInfo), storageImage(kPictureBinding, &pictureInfo)};
    const VkDescriptorSet      textures = in.scene->textureSet();
    m_gridPipeline.dispatch(cmd, writes, &push, in.extent, kGroupSize, std::span(&textures, 1));
  } else {
    const VkWriteDescriptorSet writes[] = {storageImage(kPictureBinding, &pictureInfo)};
    m_gridOpen.dispatch(cmd, writes, &push, in.extent, kGroupSize);
  }
  nvvk::cmdImageMemoryBarrier(cmd, {.image        = in.picture,
                                    .oldLayout    = VK_IMAGE_LAYOUT_GENERAL,
                                    .newLayout    = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT});
}

void SelectionPass::recordPicks(VkCommandBuffer cmd, const Inputs& in) {
  if(m_waiting.empty())
    return;
  std::vector<Waiting> waiting = std::exchange(m_waiting, {});
  // a picture held while a scene builds: nothing to trace it against, and nothing picked
  if(in.held) {
    for(Waiting& pick : waiting)
      pick.done({.held = true});
    return;
  }
  if(in.extent.width == 0 || in.extent.height == 0) {
    for(Waiting& pick : waiting)
      pick.done({});
    return;
  }
  // where each meets the ground, on the CPU
  const auto groundOf = [&](glm::vec2 at) -> std::optional<glm::vec4> {
    if(!in.ground)
      return std::nullopt;
    return groundMet(in.ray, pickPixel(at, in.extent.width, in.extent.height), in.extent.width, in.extent.height, *in.ground);
  };
  // no scene to meet: each finds the ground or nothing, at once
  if(!in.scene || in.scene->empty() || !in.scene->textureSet()) {
    for(Waiting& pick : waiting) {
      Pick found;
      if(const auto ground = groundOf(pick.at))
        found = {.position = glm::vec3(*ground), .distance = ground->w, .ground = true};
      pick.done(found);
    }
    return;
  }
  nvvk::ResourceAllocator&                           alloc = m_device->allocator();
  const VkAccelerationStructureKHR                   tlas  = in.scene->tlas();
  const VkWriteDescriptorSetAccelerationStructureKHR tlasInfo{
      .sType                      = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
      .accelerationStructureCount = 1,
      .pAccelerationStructures    = &tlas,
  };
  const VkWriteDescriptorSet writes[]   = {tlasWrite(&tlasInfo)};
  const VkDescriptorSet      textures   = in.scene->textureSet();
  bool                       dispatched = false;
  for(Waiting& pick : waiting) {
    InFlight flight{.done = std::move(pick.done), .scene = in.scene, .ground = groundOf(pick.at)};
    // written by the GPU and read by the host, which an address reaches as the shader writes it
    if(const VkResult r = alloc.createBuffer(flight.buffer, sizeof(shaderio::GpuPick),
                                             VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT,
                                             VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                             VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT);
       r != VK_SUCCESS) {
      LOGW("Selection: a pick's buffer could not be made (%s): it finds nothing\n", string_VkResult(r));
      flight.done({});
      continue;
    }
    shaderio::SelectionPush push = pushOf(in);
    push.pick                    = flight.buffer.address;
    push.pixel                   = pickPixel(pick.at, in.extent.width, in.extent.height);
    m_pick.dispatch(cmd, writes, &push, {1, 1}, kPickGroupSize, std::span(&textures, 1));
    m_inFlight.push_back(std::move(flight));
    dispatched = true;
  }
  if(dispatched)  // what they found to the host once the frame is done
    nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                           VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_ACCESS_2_HOST_READ_BIT);
}

bool SelectionPass::ensureIds(VkExtent2D extent) {
  if(m_idImage.image && sameSize(m_idExtent, extent))
    return true;
  nvvk::ResourceAllocator& alloc = m_device->allocator();
  if(m_idImage.image)
    vkQueueWaitIdle(m_device->queue().queue);  // earlier frames may still read it
  alloc.destroyImage(m_idImage);
  m_idExtent = {};
  if(const VkResult r = makeImage(alloc, m_idImage, kIdFormat, VK_IMAGE_USAGE_STORAGE_BIT, extent); r != VK_SUCCESS) {
    LOGE("Selection: the %u x %u image of each pixel's prop could not be made (%s): the selection isn't outlined\n",
         extent.width, extent.height, string_VkResult(r));
    return false;
  }
  m_idExtent = extent;
  m_idsFresh = true;
  m_idsStale = true;
  return true;
}

void SelectionPass::recordOutline(VkCommandBuffer cmd, const Inputs& in) {
  if(m_selected == 0 || !in.picture || in.extent.width == 0 || in.extent.height == 0)
    return;
  if(in.held) {
    // no scene to trace each pixel's prop against: drawn from them as traced for the picture held, if
    // they were, and not traced again until a scene comes
    if(!m_idsShown || !sameSize(m_idExtent, in.extent))
      return;
  } else if(!in.scene || in.scene->empty() || !in.scene->textureSet() || !ensureIds(in.extent))
    return;
  shaderio::SelectionPush push = pushOf(in);
  const VkDescriptorImageInfo idsInfo{.imageView = m_idImage.descriptor.imageView, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  if(m_idsStale && !in.held) {
    // written whole, once the last frame's outline has read it
    nvvk::cmdImageMemoryBarrier(cmd, {.image         = m_idImage.image,
                                      .oldLayout     = m_idsFresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL,
                                      .newLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                      .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                      .dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                      .srcAccessMask = VK_ACCESS_2_NONE,
                                      .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
    m_idsFresh                                              = false;
    const VkAccelerationStructureKHR                   tlas = in.scene->tlas();
    const VkWriteDescriptorSetAccelerationStructureKHR tlasInfo{
        .sType                      = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .accelerationStructureCount = 1,
        .pAccelerationStructures    = &tlas,
    };
    const VkWriteDescriptorSet writes[] = {tlasWrite(&tlasInfo), storageImage(kIdsBinding, &idsInfo)};
    const VkDescriptorSet      textures = in.scene->textureSet();
    m_idsTimer.begin(cmd);
    m_ids.dispatch(cmd, writes, &push, in.extent, kGroupSize, std::span(&textures, 1));
    m_idsTimer.end(cmd);
    nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                           VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    m_idsStale = false;
  }

  // the picture, as the develop pass left it and a capture may have copied it, drawn over in place
  nvvk::cmdImageMemoryBarrier(cmd, {.image     = in.picture,
                                    .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                    .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
  push.selected = m_selected;
  const VkDescriptorImageInfo pictureInfo{.imageView = in.pictureView, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkWriteDescriptorSet writes[] = {storageImage(kIdsBinding, &idsInfo), storageImage(kPictureBinding, &pictureInfo)};
  m_outlineTimer.begin(cmd);
  m_outline.dispatch(cmd, writes, &push, in.extent, kGroupSize);
  m_outlineTimer.end(cmd);
  nvvk::cmdImageMemoryBarrier(cmd, {.image         = in.picture,
                                    .oldLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                    .newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    .srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                    .dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                    .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT});
}

void SelectionPass::submitted(uint64_t signal) {
  for(InFlight& flight : m_inFlight)
    if(flight.signal == kNotSubmitted)
      flight.signal = signal;
}

void SelectionPass::poll(uint64_t completed) {
  if(m_inFlight.empty())
    return;
  // taken out first: a callback may ask for another
  std::vector<InFlight> done;
  for(auto it = m_inFlight.begin(); it != m_inFlight.end();) {
    if(it->signal != kNotSubmitted && it->signal <= completed) {
      done.push_back(std::move(*it));
      it = m_inFlight.erase(it);
    } else
      ++it;
  }
  nvvk::ResourceAllocator& alloc = m_device->allocator();
  for(InFlight& flight : done) {
    Pick              pick;
    shaderio::GpuPick found{};
    if(flight.buffer.mapping && alloc.invalidateBuffer(flight.buffer) == VK_SUCCESS) {
      std::memcpy(&found, flight.buffer.mapping, sizeof(found));
      // the ground where it is nearer than the scene's hit by the path tracer's margin (shaders/ground.h)
      const bool sceneHit = found.position.w >= 0.0f;
      if(flight.ground && (!sceneHit || flight.ground->w < found.position.w * (1.0f - shaderio::kGroundMargin)))
        pick = {.position = glm::vec3(*flight.ground), .distance = flight.ground->w, .ground = true};
      else if(sceneHit) {
        const std::optional<HitOwner> owner = flight.scene->ownerOf(found.instance, found.geometry);
        pick                                = {.hit      = true,
                                               .prop     = owner ? owner->prop : 0,
                                               .node     = owner ? owner->node : 0,
                                               .part     = owner ? owner->part : 0,
                                               .position = glm::vec3(found.position),
                                               .distance = found.position.w,
                                               .surface  = surfaceOf(found)};
      }
    } else
      LOGW("Selection: a pick couldn't be read back: it finds nothing\n");
    alloc.destroyBuffer(flight.buffer);
    flight.scene.reset();  // a scene replaced since goes now, if nothing else holds it
    flight.done(pick);
  }
}

}  // namespace fv::render
