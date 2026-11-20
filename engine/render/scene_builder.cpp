#include "engine/render/scene_builder.hpp"

#include "engine/render/device.hpp"

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <chrono>
#include <format>
#include <limits>
#include <mutex>

namespace fv::render {

std::string SceneBuilder::init(Device& device, nvvk::ResourceAllocator& alloc) {
  m_device           = &device;
  m_alloc            = &alloc;
  m_queue            = device.uploadQueue() ? device.uploadQueue() : &device.queue();
  const VkDevice dev = device.context().getDevice();
  m_staging.init(&alloc);

  const VkCommandPoolCreateInfo poolInfo{
      .sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
      .flags            = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
      .queueFamilyIndex = m_queue->familyIndex,
  };
  const VkCommandBufferAllocateInfo cmdInfo{.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                            .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                            .commandBufferCount = 1};
  VkSemaphoreTypeCreateInfo         timelineInfo{.sType         = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
                                                 .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
  const VkSemaphoreCreateInfo semaphoreInfo{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &timelineInfo};

  VkResult r = vkCreateCommandPool(dev, &poolInfo, nullptr, &m_pool);
  if(r == VK_SUCCESS) {
    VkCommandBufferAllocateInfo allocInfo = cmdInfo;
    allocInfo.commandPool                 = m_pool;
    r                                     = vkAllocateCommandBuffers(dev, &allocInfo, &m_cmd);
  }
  if(r == VK_SUCCESS)
    r = vkCreateSemaphore(dev, &semaphoreInfo, nullptr, &m_timeline);
  if(r != VK_SUCCESS) {
    deinit();
    return std::format("The scene builder's commands could not be set up ({}).", string_VkResult(r));
  }
  return {};
}

void SceneBuilder::deinit() {
  if(!m_device)
    return;
  const VkDevice dev = m_device->context().getDevice();
  if(m_timeline)
    vkDestroySemaphore(dev, m_timeline, nullptr);
  if(m_pool)
    vkDestroyCommandPool(dev, m_pool, nullptr);  // frees its command buffer too
  m_staging.deinit();
  m_timeline = VK_NULL_HANDLE;
  m_pool     = VK_NULL_HANDLE;
  m_cmd      = VK_NULL_HANDLE;
  m_built    = 0;
  m_queue    = nullptr;
  m_alloc    = nullptr;
  m_device   = nullptr;
}

bool SceneBuilder::besideFrames() const {
  return m_device && m_device->uploadQueue();
}

std::string SceneBuilder::build(const scene::Scene& scene, GpuScene& into) {
  const auto     started = std::chrono::steady_clock::now();
  const VkDevice dev     = m_device->context().getDevice();
  // whatever was made or staged for a build that won't run
  auto discard = [&] {
    m_staging.cancelAppended();
    m_staging.releaseStaging(true);
    into.destroy();
  };
  auto fail = [&](std::string_view what, VkResult result) {
    discard();
    return std::format("{} ({})", what, string_VkResult(result));
  };

  VkResult                       r = vkResetCommandPool(dev, m_pool, 0);
  const VkCommandBufferBeginInfo begin{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                       .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
  if(r == VK_SUCCESS)
    r = vkBeginCommandBuffer(m_cmd, &begin);
  if(r != VK_SUCCESS)
    return fail("the scene's build could not be recorded", r);
  std::string error = into.create(*m_device, *m_alloc, m_staging, m_cmd, scene);
  r                 = vkEndCommandBuffer(m_cmd);
  if(!error.empty()) {
    discard();
    return error;
  }
  if(r != VK_SUCCESS)
    return fail("the scene's build could not be recorded", r);

  const uint64_t done = m_built + 1;
  const VkCommandBufferSubmitInfo cmdInfo{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = m_cmd};
  const VkSemaphoreSubmitInfo signal{
      .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
      .semaphore = m_timeline,
      .value     = done,
      .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
  };
  const VkSubmitInfo2 submit{
      .sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
      .commandBufferInfoCount   = 1,
      .pCommandBufferInfos      = &cmdInfo,
      .signalSemaphoreInfoCount = 1,
      .pSignalSemaphoreInfos    = &signal,
  };
  {
    std::lock_guard lock(m_device->queueLock());
    r = vkQueueSubmit2(m_queue->queue, 1, &submit, VK_NULL_HANDLE);
  }
  if(r != VK_SUCCESS)
    return fail("the scene's build could not be sent to the GPU", r);

  // waiting here, on this thread, is the point: the render thread carries on drawing meanwhile
  const VkSemaphoreWaitInfo wait{
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &m_timeline, .pValues = &done};
  if(r = vkWaitSemaphores(dev, &wait, std::numeric_limits<uint64_t>::max()); r != VK_SUCCESS)
    return fail("the scene's build failed on the GPU", r);
  m_built = done;
  m_staging.releaseStaging(true);
  into.built(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
  return {};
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
