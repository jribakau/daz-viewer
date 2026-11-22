#include "engine/render/scene_builder.hpp"

#include "engine/core/parallel.hpp"
#include "engine/render/device.hpp"
#include "engine/render/memory_budget.hpp"

#include <nvutils/logger.hpp>

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <numeric>
#include <set>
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
// A copy into a staging slot of more than this many bytes is shared between the pool's threads, a run of
// this size each: one thread copies about 8 GB/s, so a figure's hair (a few hundred MB an edit) is copied
// up in tens of ms by one, a quarter of that by four
constexpr size_t kCopyRunBytes = size_t(4) << 20;

// Copies `bytes` from `from` into `to`, a large copy on the pool's threads
void copyBytes(std::byte* to, const std::byte* from, size_t bytes) {
  if(bytes <= kCopyRunBytes) {
    std::memcpy(to, from, bytes);
    return;
  }
  core::parallelFor((bytes + kCopyRunBytes - 1) / kCopyRunBytes, core::backgroundThreads(), [&](size_t run) {
    const size_t at = run * kCopyRunBytes;
    std::memcpy(to + at, from + at, std::min(kCopyRunBytes, bytes - at));
  });
}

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
  m_hidden.reset();
  m_previous.reset();
  m_previousScene.reset();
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

std::string SceneBuilder::build(std::shared_ptr<const scene::RenderScene> scene,
                                const std::shared_ptr<GpuScene>&          into,
                                const DropDrawn&                          dropDrawn,
                                uint64_t                                  framesToCome) {
  const auto started = std::chrono::steady_clock::now();
  auto       fail    = [&](std::string what) {
    (void)waitFor(m_submitted);  // nothing may still read what goes now (a lost GPU reads nothing)
    into->destroy();
    return what;
  };

  // nothing placed (a scene file whose props are none this app draws yet, or every one hidden): an empty
  // scene, which the renderer draws as the empty stage, rather than buffers of no size, which Vulkan refuses.
  // What its props hidden drew is kept all the same.
  if(scene->placements.empty() || scene->parts.empty()) {
    into->destroy();
    m_hidden = GpuScene::keepHidden(*scene, m_previous.get(), m_hidden.get());
    m_previous.reset();
    m_previousScene.reset();
    return {};
  }
  // on the version built last, sharing what didn't change, where that fits beside the scenes held; else
  // without what the props hidden kept, which goes first (the old renderer's letGoHidden)
  if(m_previous) {
    if(std::string error = into->plan(*m_device, *scene, m_previous, m_textures, false, m_hidden); !error.empty())
      return fail(std::move(error));
    if(makeRoom(*into, {}, framesToCome).empty())
      return make(std::move(scene), into, started);
    if(m_hidden) {
      LOGI("Scene build: the update doesn't fit beside the scenes held: what the props hidden kept let go of\n");
      m_hidden.reset();
      if(std::string error = into->plan(*m_device, *scene, m_previous, m_textures); !error.empty())
        return fail(std::move(error));
      if(makeRoom(*into, {}, framesToCome).empty())
        return make(std::move(scene), into, started);
    }
    LOGI("Scene build: the update doesn't fit beside the scenes held: built whole\n");
  }
  // whole: beside them, or once they are freed (on what the props hidden kept, where nothing was drawn)
  if(std::string error = into->plan(*m_device, *scene, nullptr, m_textures, false, m_hidden); !error.empty())
    return fail(std::move(error));
  if(std::string error = makeRoom(*into, dropDrawn, framesToCome); !error.empty())
    return fail(std::move(error));
  return make(std::move(scene), into, started);
}

bool SceneBuilder::polish(const std::shared_ptr<GpuScene>& into, uint64_t framesToCome) {
  if(!polishable() || !m_previousScene)
    return false;
  const auto started = std::chrono::steady_clock::now();
  if(!into->plan(*m_device, *m_previousScene, m_previous, m_textures, true, m_hidden).empty()
     || !makeRoom(*into, {}, framesToCome).empty()) {
    into->destroy();
    return false;
  }
  return make(m_previousScene, into, started).empty();
}

std::string SceneBuilder::make(std::shared_ptr<const scene::RenderScene> scene,
                               const std::shared_ptr<GpuScene>&          into,
                               std::chrono::steady_clock::time_point     started) {
  auto fail = [&](std::string what) {
    (void)waitFor(m_submitted);  // nothing may still read what goes now (a lost GPU reads nothing)
    into->destroy();
    return what;
  };
  const bool                    tookTextures = into->takesTextures();
  std::vector<GpuScene::Upload> uploads;
  if(std::string error = into->create(*m_alloc, uploads); !error.empty())
    return error;
  if(const VkResult r = upload(uploads); r != VK_SUCCESS)
    return fail(std::format("the scene's geometry could not be copied to the GPU ({})", string_VkResult(r)));
  // waiting here, on this thread, is the point: the render thread carries on drawing meanwhile
  if(std::string error = into->build([this](const GpuScene::Record& record) { return run(record); }); !error.empty())
    return fail(std::move(error));
  m_built    = m_submitted;
  m_textures = into->textures();
  m_hidden   = into->keptHidden();
  into->built(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
  std::erase_if(m_scenes, [](const std::weak_ptr<const GpuScene>& held) { return held.expired(); });
  m_scenes.push_back(into);
  m_previous      = into;
  m_previousScene = std::move(scene);

  const GpuScene::Stats& stats  = into->stats();
  const std::string      update = stats.update();
  LOGI(
      "Scene build: %.0f MB on the GPU (%.0f MB of acceleration structures, %.0f MB of textures%s), built in %.1f ms%s%s; "
      "%u BLASes compacted from %.0f MB to %.0f MB in %u batches, %.0f ms of it\n",
      double(into->memoryBytes() + into->textureMemoryBytes()) / kBytesPerMb, double(stats.accelerationBytes) / kBytesPerMb,
      double(into->textureMemoryBytes()) / kBytesPerMb, tookTextures ? ", the scene before's" : "", stats.buildMs,
      update.empty() ? "" : ": ", update.c_str(), stats.compactedBlases, double(stats.compactedFrom) / kBytesPerMb,
      double(stats.compactedTo) / kBytesPerMb, stats.compactBatches, stats.compactMs);
  return {};
}

std::string SceneBuilder::makeRoom(const GpuScene& into, const DropDrawn& dropDrawn, uint64_t framesToCome) {
  const MemoryNeed&            need      = into.need();
  const uint64_t               headroom  = kBuildHeadroom + framesToCome;
  const MemoryBudget           budget    = m_device->memoryBudget();
  const uint64_t               droppable = droppableBytes(into);
  const BuildRoom              room      = roomForBuild(need.total(), budget, droppable, headroom);
  const auto                   gb        = [](uint64_t bytes) { return double(bytes) / kBytesPerGb; };
  static constexpr const char* kSaid[]   = {"beside the scenes held", "once the scenes held are freed", "not at all"};
  LOGI(
      "Scene build: needs %.2f GB (buffers %.2f, BLASes %.2f and %.2f compacting, TLAS %.2f, scratch %.2f, new textures %.2f) "
      "and %.2f GB to spare (%.2f of it the frames' images to come); Figure Viewer uses %.2f GB (%.2f of it room in VMA's "
      "blocks) of its %.2f GB budget on the GPU's %.2f GB%s, %.2f GB of it the scenes held: it builds %s\n",
      gb(need.total()), gb(need.buffers), gb(need.blases), gb(need.compaction), gb(need.tlas), gb(need.scratch), gb(need.textures),
      gb(headroom), gb(framesToCome), gb(budget.usage), gb(budget.unused), gb(budget.budget), gb(budget.heapSize),
      budget.fromOs ? "" : " (VMA's guess: the driver has no VK_EXT_memory_budget)", gb(droppable), kSaid[size_t(room)]);
  const auto noRoom = [&](const MemoryBudget& now, uint64_t freeable) {
    return std::format(
        "the GPU hasn't the memory for it: it needs {:.1f} GB with {:.1f} GB to spare, where the system lets "
        "Figure Viewer use {:.1f} GB of the GPU's {:.1f} GB now (other programs hold the rest), {:.1f} GB of "
        "that free{}. Close other programs that use the GPU, or show fewer props",
        gb(need.total()), gb(headroom), gb(now.budget), gb(now.heapSize), gb(now.available()),
        freeable > 0 ? std::format(" and {:.1f} GB more once the scene drawn is gone", gb(freeable)) : "");
  };
  if(room == BuildRoom::Beside)
    return {};
  if(room == BuildRoom::None || !dropDrawn)
    return noRoom(budget, droppable);
  // the scenes held go first, the version built last among them: the textures this one doesn't take
  // with them. Those alone (no scene held, the empty stage drawn) go here, the picture drawn left as it is.
  m_previous.reset();
  m_previousScene.reset();
  m_hidden.reset();
  if(!into.takesTextures())
    m_textures.reset();
  const auto dropping = std::chrono::steady_clock::now();
  const bool held =
      std::ranges::any_of(m_scenes, [](const std::weak_ptr<const GpuScene>& scene) { return !scene.expired(); });
  if(held && !dropDrawn())
    return "the viewport stopped before the scene drawn could make room for it";
  // what they gave back, VMA's room in its blocks included (a block it keeps once it empties): what was
  // foreseen, but for other programs growing meanwhile
  const MemoryBudget after = m_device->memoryBudget();
  LOGI(
      "Scene build: the scenes held freed in %.0f ms; Figure Viewer now uses %.2f GB (%.2f of it room in VMA's blocks) "
      "of its %.2f GB budget\n",
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - dropping).count(), gb(after.usage),
      gb(after.unused), gb(after.budget));
  if(roomForBuild(need.total(), after, 0, headroom) != BuildRoom::Beside)
    return noRoom(after, 0);
  return {};
}

uint64_t SceneBuilder::droppableBytes(const GpuScene& into) {
  // each piece once, however many of the scenes held share it, their images too; but what `into` shares of
  // them (a set of images it takes whole, or single images, vertex sets and BLASes a prop hidden kept),
  // which stays: seen first, so not counted
  std::set<const void*> seen;
  uint64_t              bytes = 0;
  into.markShared(seen);
  std::erase_if(m_scenes, [](const std::weak_ptr<const GpuScene>& held) { return held.expired(); });
  for(const std::weak_ptr<const GpuScene>& held : m_scenes)
    if(const std::shared_ptr<const GpuScene> scene = held.lock())
      scene->countMemory(seen, bytes);
  // the last build's textures, kept for the next to take, which no scene held may hold any more (an empty
  // scene drawn since, a build that took them and failed), and what the props hidden kept: makeRoom lets
  // them go with the scenes
  if(m_textures && !into.takesTextures())
    GpuScene::countTextureMemory(*m_textures, seen, bytes);
  if(m_hidden)
    GpuScene::countHiddenMemory(*m_hidden, seen, bytes);
  return bytes;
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
        copyBytes(reinterpret_cast<std::byte*>(slot.staging.mapping) + filled, upload.bytes.data() + written, size_t(n));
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
      copyBytes(reinterpret_cast<std::byte*>(m_slots[m_nextSlot].staging.mapping) + start,
                upload.bytes.data() + row * rowBytes, size_t(rows * rowBytes));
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

VkResult SceneBuilder::run(const GpuScene::Record& record) {
  const VkCommandBufferBeginInfo begin{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                       .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
  if(const VkResult r = vkBeginCommandBuffer(m_buildCmd, &begin); r != VK_SUCCESS)
    return r;
  const VkResult recorded = record(m_buildCmd);
  if(const VkResult r = vkEndCommandBuffer(m_buildCmd); r != VK_SUCCESS || recorded != VK_SUCCESS)
    return recorded != VK_SUCCESS ? recorded : r;
  const uint64_t done = submit(m_buildCmd);
  return done == 0 ? VK_ERROR_UNKNOWN : waitFor(done);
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
