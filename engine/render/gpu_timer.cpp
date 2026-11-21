#include "engine/render/gpu_timer.hpp"

#include "engine/render/device.hpp"

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <format>
#include <vector>

namespace fv::render {

namespace {
constexpr double kMsPerNs = 1e-6;
}  // namespace

std::string GpuTimer::init(const Device& device) {
  const VkPhysicalDevice gpu         = device.context().getPhysicalDevice();
  uint32_t               familyCount = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(gpu, &familyCount, nullptr);
  std::vector<VkQueueFamilyProperties> families(familyCount);
  vkGetPhysicalDeviceQueueFamilyProperties(gpu, &familyCount, families.data());
  const uint32_t validBits = families.at(device.queue().familyIndex).timestampValidBits;
  if(validBits == 0)
    return {};  // no clock on this queue: silent

  VkPhysicalDeviceProperties properties{};
  vkGetPhysicalDeviceProperties(gpu, &properties);
  m_msPerTick = double(properties.limits.timestampPeriod) * kMsPerNs;
  m_tickMask  = validBits >= 64 ? ~uint64_t(0) : (uint64_t(1) << validBits) - 1;

  m_device = device.context().getDevice();
  const VkQueryPoolCreateInfo poolInfo{
      .sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
      .queryType  = VK_QUERY_TYPE_TIMESTAMP,
      .queryCount = 2 * kSlots,
  };
  if(const VkResult r = vkCreateQueryPool(m_device, &poolInfo, nullptr, &m_pool); r != VK_SUCCESS) {
    m_device = VK_NULL_HANDLE;
    return std::format("The GPU timer's queries could not be made ({}).", string_VkResult(r));
  }
  return {};
}

void GpuTimer::deinit() {
  if(m_pool)
    vkDestroyQueryPool(m_device, m_pool, nullptr);
  m_pool   = VK_NULL_HANDLE;
  m_device = VK_NULL_HANDLE;
  m_pending.fill(false);
  m_next = 0;
}

void GpuTimer::begin(VkCommandBuffer cmd) {
  if(!m_pool)
    return;
  m_pending[m_next] = false;  // not read back in time: its stretch is lost
  vkCmdResetQueryPool(cmd, m_pool, 2 * m_next, 2);
  vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, m_pool, 2 * m_next);
}

void GpuTimer::end(VkCommandBuffer cmd, uint32_t things) {
  if(!m_pool)
    return;
  vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, m_pool, 2 * m_next + 1);
  m_pending[m_next] = true;
  m_things[m_next]  = std::max(things, 1u);
  m_next            = (m_next + 1) % kSlots;
}

void GpuTimer::poll() {
  for(uint32_t slot = 0; slot < kSlots; ++slot) {
    if(!m_pending[slot])
      continue;
    struct Result {
      uint64_t ticks;
      uint64_t available;
    };
    std::array<Result, 2> results{};
    const VkResult r = vkGetQueryPoolResults(m_device, m_pool, 2 * slot, 2, sizeof(results), results.data(), sizeof(Result),
                                             VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if((r != VK_SUCCESS && r != VK_NOT_READY) || results[0].available == 0 || results[1].available == 0)
      continue;
    m_pending[slot]      = false;
    const uint64_t ticks = ((results[1].ticks - results[0].ticks) & m_tickMask);
    const double   ms    = double(ticks) * m_msPerTick;
    m_lastMs             = ms / m_things[slot];
    m_totalMs += ms;
    m_count += m_things[slot];
  }
}

}  // namespace fv::render
