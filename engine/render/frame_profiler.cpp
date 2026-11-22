#include "engine/render/frame_profiler.hpp"

#include "engine/render/device.hpp"

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <format>
#include <vector>

namespace fv::render {

namespace {
constexpr double kMsPerNs = 1e-6;
// Two timestamps a section: its begin's and its end's
constexpr uint32_t kStamps = 2;

static_assert(FrameProfiler::kSections <= 32, "a slot's written sections are bits of a 32-bit word");
}  // namespace

const char* FrameProfiler::name(Section section) {
  switch(section) {
    case Section::Frame:
      return "Frame";
    case Section::Settle:
      return "dForce hair settling";
    case Section::MovingTrace:
      return "Moving view: path traced";
    case Section::MovingDenoise:
      return "Moving view: DLSS-RR";
    case Section::StillSamples:
      return "Still: samples";
    case Section::StillDenoise:
      return "Still: denoised";
    case Section::Develop:
      return "Develop: bloom, exposure, tone map";
    case Section::Capture:
      return "Picture read back (Save Image, readout)";
    case Section::Selection:
      return "Picks and outline";
    case Section::Present:
      return "Present";
    case Section::Count:
      break;
  }
  return "";
}

std::string FrameProfiler::init(const Device& device) {
  const VkPhysicalDevice gpu         = device.context().getPhysicalDevice();
  uint32_t               familyCount = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(gpu, &familyCount, nullptr);
  std::vector<VkQueueFamilyProperties> families(familyCount);
  vkGetPhysicalDeviceQueueFamilyProperties(gpu, &familyCount, families.data());
  const uint32_t validBits = families.at(device.queue().familyIndex).timestampValidBits;
  if(validBits == 0)
    return {};  // the CPU's times alone
  VkPhysicalDeviceProperties properties{};
  vkGetPhysicalDeviceProperties(gpu, &properties);
  m_msPerTick = double(properties.limits.timestampPeriod) * kMsPerNs;
  m_tickMask  = validBits >= 64 ? ~uint64_t(0) : (uint64_t(1) << validBits) - 1;
  m_device    = device.context().getDevice();
  const VkQueryPoolCreateInfo info{
      .sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
      .queryType  = VK_QUERY_TYPE_TIMESTAMP,
      .queryCount = kSlots * uint32_t(kSections) * kStamps,
  };
  if(const VkResult r = vkCreateQueryPool(m_device, &info, nullptr, &m_pool); r != VK_SUCCESS) {
    m_device = VK_NULL_HANDLE;
    return std::format("The frame profiler's queries could not be made ({}).", string_VkResult(r));
  }
  return {};
}

void FrameProfiler::deinit() {
  if(m_pool)
    vkDestroyQueryPool(m_device, m_pool, nullptr);
  m_pool   = VK_NULL_HANDLE;
  m_device = VK_NULL_HANDLE;
  m_slots  = {};
}

void FrameProfiler::beginFrame(VkCommandBuffer cmd) {
  m_slot     = (m_slot + 1) % kSlots;
  Slot& slot = m_slots[m_slot];
  slot       = {};  // one not read back in time is lost
  m_inFrame  = true;
  if(m_pool)
    vkCmdResetQueryPool(cmd, m_pool, m_slot * uint32_t(kSections) * kStamps, uint32_t(kSections) * kStamps);
  begin(cmd, Section::Frame);
}

void FrameProfiler::endFrame(VkCommandBuffer cmd) {
  end(cmd, Section::Frame);
  m_slots[m_slot].pending = m_slots[m_slot].written != 0;
  m_inFrame               = false;
}

void FrameProfiler::begin(VkCommandBuffer cmd, Section section) {
  if(!m_inFrame)
    return;
  const auto s  = uint32_t(section);
  m_cpuBegan[s] = Clock::now();
  if(m_pool)
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, m_pool, (m_slot * uint32_t(kSections) + s) * kStamps);
}

void FrameProfiler::end(VkCommandBuffer cmd, Section section) {
  if(!m_inFrame)
    return;
  const auto s    = uint32_t(section);
  Slot&      slot = m_slots[m_slot];
  slot.cpuMs[s]   = std::chrono::duration<double, std::milli>(Clock::now() - m_cpuBegan[s]).count();
  slot.written |= 1u << s;
  if(m_pool)
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, m_pool, (m_slot * uint32_t(kSections) + s) * kStamps + 1);
}

void FrameProfiler::poll() {
  for(uint32_t i = 1; i <= kSlots; ++i) {
    // the oldest first, so the last frame's time is the newest read
    const uint32_t index = (m_slot + i) % kSlots;
    Slot&          slot  = m_slots[index];
    if(!slot.pending || (m_inFrame && index == m_slot))
      continue;
    struct Result {
      uint64_t ticks;
      uint64_t available;
    };
    std::array<std::array<Result, kStamps>, kSections> results{};
    bool                                               ready = true;
    if(m_pool) {
      const VkResult r = vkGetQueryPoolResults(m_device, m_pool, index * uint32_t(kSections) * kStamps,
                                               uint32_t(kSections) * kStamps, sizeof(results), results.data(), sizeof(Result),
                                               VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
      ready = r == VK_SUCCESS || r == VK_NOT_READY;
      // the frame's own end comes last: once it is there, every section's is
      const auto& frame = results[size_t(Section::Frame)];
      ready             = ready && frame[0].available != 0 && frame[1].available != 0;
    }
    if(!ready)
      continue;
    slot.pending = false;
    std::lock_guard lock(m_mutex);
    for(size_t s = 0; s < kSections; ++s) {
      if(!(slot.written & (1u << s))) {
        if(++m_unseenFor[s] > kForgetAfterFrames)
          m_times.seen[s] = false;
        continue;
      }
      const double gpu = m_pool && results[s][1].available ?
                             double((results[s][1].ticks - results[s][0].ticks) & m_tickMask) * m_msPerTick :
                             0.0;
      take(s, gpu, slot.cpuMs[s]);
    }
  }
}

void FrameProfiler::take(size_t section, double gpuMs, double cpuMs) {
  m_unseenFor[section] = 0;
  if(!m_times.seen[section]) {  // the first, or the first in a while: as it is
    m_times.gpuMs[section] = gpuMs;
    m_times.cpuMs[section] = cpuMs;
  } else {
    m_times.gpuMs[section] += kSmoothing * (gpuMs - m_times.gpuMs[section]);
    m_times.cpuMs[section] += kSmoothing * (cpuMs - m_times.cpuMs[section]);
  }
  m_times.seen[section] = true;
  if(section == size_t(Section::Frame))
    m_times.lastFrameGpuMs = gpuMs;
}

FrameProfiler::Times FrameProfiler::times() const {
  std::lock_guard lock(m_mutex);
  return m_times;
}

}  // namespace fv::render
