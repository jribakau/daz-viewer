#include "engine/render/scene_builder.hpp"

#include "engine/render/device.hpp"

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <numeric>
#include <chrono>
#include <cstring>
#include <format>
#include <limits>
#include <mutex>
#include <unordered_set>
#include <vector>

namespace fv::render {

namespace {

// A slot of the staging ring, in bytes. The ring is made once, at init, and kept: pinning and
// unpinning host memory holds a driver lock that stalls the render thread's vkQueueSubmit2, and a
// staging buffer made and freed per load stalled it for 140 ms after a 2 GB scene's 700 MB of
// geometry (RTX 4080). 64 MB a slot keeps the copies few and the ring small; a part larger than a
// slot is split across slots. Writing geometry straight into VRAM the CPU can see (resizable BAR)
// instead was tried: it halved the copy but made the BLAS build twice as slow.
constexpr VkDeviceSize kStagingSlotBytes = VkDeviceSize(64) << 20;

}  // namespace

std::string SceneBuilder::init(Device& device) {
  m_device           = &device;
  m_alloc            = &device.allocator();
  m_queue            = device.uploadQueue() ? device.uploadQueue() : &device.queue();
  const VkDevice dev = device.context().getDevice();

  // each command buffer is reset on its own: a slot's, while the other slot's may be in flight
  const VkCommandPoolCreateInfo poolInfo{
      .sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
      .flags            = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
      .queueFamilyIndex = m_queue->familyIndex,
  };
  VkSemaphoreTypeCreateInfo   timelineInfo{.sType         = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
                                           .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
  const VkSemaphoreCreateInfo semaphoreInfo{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &timelineInfo};

  VkResult                                       r = vkCreateCommandPool(dev, &poolInfo, nullptr, &m_pool);
  std::array<VkCommandBuffer, kStagingSlots + 1> cmds{};
  if(r == VK_SUCCESS) {
    const VkCommandBufferAllocateInfo cmdInfo{.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                              .commandPool        = m_pool,
                                              .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                              .commandBufferCount = uint32_t(cmds.size())};
    r = vkAllocateCommandBuffers(dev, &cmdInfo, cmds.data());
  }
  if(r == VK_SUCCESS)
    r = vkCreateSemaphore(dev, &semaphoreInfo, nullptr, &m_timeline);
  for(size_t i = 0; i < m_slots.size() && r == VK_SUCCESS; ++i) {
    m_slots[i].cmd = cmds[i];
    r = m_alloc->createBuffer(m_slots[i].staging, kStagingSlotBytes, VK_BUFFER_USAGE_2_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                              VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
  }
  m_buildCmd = cmds.back();
  if(r != VK_SUCCESS) {
    deinit();
    return std::format("The scene builder's staging and commands could not be set up ({}).", string_VkResult(r));
  }
  return {};
}

void SceneBuilder::deinit() {
  if(!m_device)
    return;
  const VkDevice dev = m_device->context().getDevice();
  for(Slot& slot : m_slots) {
    m_alloc->destroyBuffer(slot.staging);
    slot = {};
  }
  if(m_timeline)
    vkDestroySemaphore(dev, m_timeline, nullptr);
  if(m_pool)
    vkDestroyCommandPool(dev, m_pool, nullptr);  // frees its command buffers too
  m_timeline = VK_NULL_HANDLE;
  m_pool     = VK_NULL_HANDLE;
  m_buildCmd = VK_NULL_HANDLE;
  m_textures.reset();  // the scenes drawn hold theirs
  m_nextSlot  = 0;
  m_submitted = 0;
  m_built     = 0;
  m_queue     = nullptr;
  m_alloc     = nullptr;
  m_device    = nullptr;
}

bool SceneBuilder::besideFrames() const {
  return m_device && m_device->uploadQueue();
}

std::string SceneBuilder::build(const scene::RenderScene& scene, GpuScene& into) {
  const auto started = std::chrono::steady_clock::now();
  auto       fail    = [&](std::string_view what, VkResult result) {
    (void)waitFor(m_submitted);  // nothing may still read what goes now (a lost GPU reads nothing)
    into.destroy();
    return std::format("{} ({})", what, string_VkResult(result));
  };

  // nothing placed (a scene file whose props are none this app draws yet): an empty scene, which the
  // renderer draws as the empty stage, rather than buffers of no size, which Vulkan refuses
  if(scene.placements.empty() || scene.parts.empty()) {
    into.destroy();
    return {};
  }
  std::vector<GpuScene::Upload> uploads;
  if(std::string error = into.create(*m_device, *m_alloc, scene, uploads, m_textures); !error.empty())
    return error;
  if(const VkResult r = upload(uploads); r != VK_SUCCESS)
    return fail("the scene's geometry could not be copied to the GPU", r);

  const VkCommandBufferBeginInfo begin{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                       .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
  VkResult                       r = vkBeginCommandBuffer(m_buildCmd, &begin);
  if(r == VK_SUCCESS) {
    into.recordBuilds(m_buildCmd);
    r = vkEndCommandBuffer(m_buildCmd);
  }
  if(r != VK_SUCCESS)
    return fail("the scene's build could not be recorded", r);
  const uint64_t done = submit(m_buildCmd);
  if(done == 0)
    return fail("the scene's build could not be sent to the GPU", VK_ERROR_UNKNOWN);

  // waiting here, on this thread, is the point: the render thread carries on drawing meanwhile
  if(r = waitFor(done); r != VK_SUCCESS)
    return fail("the scene's build failed on the GPU", r);
  m_built    = done;
  m_textures = into.textures();
  into.built(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
  return {};
}

VkResult SceneBuilder::upload(std::span<const GpuScene::Upload> uploads) {
  // a copy into a buffer, or into an image's level
  struct Copy {
    VkBuffer          buffer = VK_NULL_HANDLE;
    VkBufferCopy      region{};
    VkImage           image = VK_NULL_HANDLE;
    VkBufferImageCopy imageRegion{};
  };
  std::vector<Copy>                  copies;    // the current slot's
  std::vector<VkImageMemoryBarrier2> prepares;  // the images the current slot copies into first
  std::unordered_set<VkImage>        prepared;
  VkDeviceSize                       filled = 0;

  // records and submits the current slot's copies, and moves on to the next slot
  auto send = [&]() -> VkResult {
    if(copies.empty())
      return VK_SUCCESS;
    Slot& slot = m_slots[m_nextSlot];
    if(m_alloc->isNonCoherentlyMapped(slot.staging))
      m_alloc->flushBuffer(slot.staging, 0, filled);
    const VkCommandBufferBeginInfo begin{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                         .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VkResult                       r = vkBeginCommandBuffer(slot.cmd, &begin);
    if(r != VK_SUCCESS)
      return r;
    if(!prepares.empty()) {
      const VkDependencyInfo dependency{.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                        .imageMemoryBarrierCount = uint32_t(prepares.size()),
                                        .pImageMemoryBarriers    = prepares.data()};
      vkCmdPipelineBarrier2(slot.cmd, &dependency);
    }
    for(const Copy& copy : copies)
      if(copy.image)
        vkCmdCopyBufferToImage(slot.cmd, slot.staging.buffer, copy.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy.imageRegion);
      else
        vkCmdCopyBuffer(slot.cmd, slot.staging.buffer, copy.buffer, 1, &copy.region);
    if(r = vkEndCommandBuffer(slot.cmd); r != VK_SUCCESS)
      return r;
    slot.done = submit(slot.cmd);
    if(slot.done == 0)
      return VK_ERROR_UNKNOWN;
    copies.clear();
    prepares.clear();
    filled     = 0;
    m_nextSlot = (m_nextSlot + 1) % m_slots.size();
    return VK_SUCCESS;
  };
  // the slot's last copy must have run before its memory is written again
  auto claimSlot = [&]() -> VkResult { return filled == 0 ? waitFor(m_slots[m_nextSlot].done) : VK_SUCCESS; };

  for(const GpuScene::Upload& upload : uploads) {
    if(!upload.image) {
      VkDeviceSize written = 0;
      while(written < upload.bytes.size()) {
        if(const VkResult r = claimSlot(); r != VK_SUCCESS)
          return r;
        Slot&              slot = m_slots[m_nextSlot];
        const VkDeviceSize n    = std::min(VkDeviceSize(upload.bytes.size()) - written, kStagingSlotBytes - filled);
        std::memcpy(slot.staging.mapping + filled, upload.bytes.data() + written, size_t(n));
        copies.push_back(
            {.buffer = upload.buffer, .region = {.srcOffset = filled, .dstOffset = upload.offset + written, .size = n}});
        filled += n;
        written += n;
        if(filled == kStagingSlotBytes)
          if(const VkResult r = send(); r != VK_SUCCESS)
            return r;
      }
      continue;
    }

    // an image's level, by whole rows of its format's blocks; each copy's start a whole block (and a
    // multiple of 4 bytes) into the slot
    if(prepared.insert(upload.image).second)
      prepares.push_back({.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                          .srcStageMask        = VK_PIPELINE_STAGE_2_NONE,
                          .srcAccessMask       = VK_ACCESS_2_NONE,
                          .dstStageMask        = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                          .dstAccessMask       = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                          .oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED,
                          .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                          .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                          .image               = upload.image,
                          .subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, upload.levels, 0, 1}});
    const uint32_t     blockRows = (upload.extent.height + upload.block.height - 1) / upload.block.height;
    const VkDeviceSize rowBytes =
        VkDeviceSize((upload.extent.width + upload.block.width - 1) / upload.block.width) * upload.blockBytes;
    const VkDeviceSize alignment = std::lcm(VkDeviceSize(upload.blockBytes), VkDeviceSize(4));
    for(uint32_t row = 0; row < blockRows;) {
      if(const VkResult r = claimSlot(); r != VK_SUCCESS)
        return r;
      const VkDeviceSize start = (filled + alignment - 1) / alignment * alignment;
      const VkDeviceSize fit   = start < kStagingSlotBytes ? (kStagingSlotBytes - start) / rowBytes : 0;
      if(fit == 0) {
        if(filled == 0)
          return VK_ERROR_OUT_OF_HOST_MEMORY;  // a row of blocks wider than a slot: no image is near that
        if(const VkResult r = send(); r != VK_SUCCESS)
          return r;
        continue;
      }
      const uint32_t rows = uint32_t(std::min<VkDeviceSize>(fit, blockRows - row));
      std::memcpy(m_slots[m_nextSlot].staging.mapping + start, upload.bytes.data() + row * rowBytes, size_t(rows * rowBytes));
      const uint32_t top = row * upload.block.height;
      copies.push_back({.image = upload.image,
                        .imageRegion = {.bufferOffset      = start,
                                        .bufferRowLength   = 0,
                                        .bufferImageHeight = 0,
                                        .imageSubresource  = {VK_IMAGE_ASPECT_COLOR_BIT, upload.level, 0, 1},
                                        .imageOffset       = {0, int32_t(top), 0},
                                        .imageExtent = {upload.extent.width,
                                                        std::min(rows * upload.block.height, upload.extent.height - top), 1}}});
      filled = start + rows * rowBytes;
      row += rows;
      if(filled == kStagingSlotBytes)  // full: a buffer's copy after it would be of nothing
        if(const VkResult r = send(); r != VK_SUCCESS)
          return r;
    }
  }
  return send();
}

uint64_t SceneBuilder::submit(VkCommandBuffer cmd) {
  const uint64_t                  value = m_submitted + 1;
  const VkCommandBufferSubmitInfo cmdInfo{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = cmd};
  const VkSemaphoreSubmitInfo     signal{
      .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
      .semaphore = m_timeline,
      .value     = value,
      .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
  };
  const VkSubmitInfo2 submitInfo{
      .sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
      .commandBufferInfoCount   = 1,
      .pCommandBufferInfos      = &cmdInfo,
      .signalSemaphoreInfoCount = 1,
      .pSignalSemaphoreInfos    = &signal,
  };
  std::lock_guard lock(m_device->queueLock());
  if(vkQueueSubmit2(m_queue->queue, 1, &submitInfo, VK_NULL_HANDLE) != VK_SUCCESS)
    return 0;
  m_submitted = value;
  return value;
}

VkResult SceneBuilder::waitFor(uint64_t value) const {
  if(value == 0)
    return VK_SUCCESS;
  const VkSemaphoreWaitInfo wait{
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &m_timeline, .pValues = &value};
  return vkWaitSemaphores(m_device->context().getDevice(), &wait, std::numeric_limits<uint64_t>::max());
}

VkSemaphoreSubmitInfo SceneBuilder::ready() const {
  return {
      .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
      .semaphore = m_timeline,
      .value     = m_built,
      .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
  };
}

}  // namespace fv::render
