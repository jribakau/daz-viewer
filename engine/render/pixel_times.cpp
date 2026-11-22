#include "engine/render/pixel_times.hpp"

#include "engine/render/shaders/display_modes.h"

#include <nvutils/logger.hpp>
#include <nvvk/barriers.hpp>
#include <nvvk/resource_allocator.hpp>
#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>

namespace fv::render {

namespace {
constexpr VkDeviceSize kSumsBytes = VkDeviceSize(PixelTimeSums::kSlots) * shaderio::kPixelTimeWords * sizeof(uint32_t);

// The kind and prop a slot sums
PixelTimeShare shareOf(uint32_t slot) {
  using namespace shaderio;
  if(slot == kPixelTimeSky)
    return {.kind = PixelTimeKind::Sky};
  if(slot == kPixelTimeGround)
    return {.kind = PixelTimeKind::Ground};
  if(slot >= kPixelTimeProp)
    return {.kind = PixelTimeKind::Prop, .prop = slot - kPixelTimeProp};
  return {.kind = PixelTimeKind::Rest};
}
}  // namespace

PixelTimeReading readPixelTimes(std::span<const uint32_t> sums) {
  PixelTimeReading out;
  const size_t     words = shaderio::kPixelTimeWords;
  for(size_t i = 0; i + words <= sums.size(); i += words) {
    const uint64_t samples = sums[i + 2];
    if(samples == 0)
      continue;
    const uint64_t units = (uint64_t(sums[i + 1]) << 32) | sums[i];
    const PixelTimeReading::Slot slot{.slot = uint32_t(i / words), .ticks = units << shaderio::kPixelTimeUnitShift, .samples = samples};
    out.ticks += slot.ticks;
    out.samples += slot.samples;
    out.taken.push_back(slot);
  }
  return out;
}

std::vector<PixelTimeShare> PixelTimeReading::shares(size_t top) const {
  std::vector<Slot> order = taken;
  // by time, then by slot, so equal shares keep one order
  std::ranges::sort(order,
                    [](const Slot& a, const Slot& b) { return a.ticks != b.ticks ? a.ticks > b.ticks : a.slot < b.slot; });
  const double average = samples > 0 ? double(ticks) / double(samples) : 0.0;
  const auto   line    = [&](PixelTimeShare share, uint64_t t, uint64_t n) {
    share.share   = ticks > 0 ? double(t) / double(ticks) : 0.0;
    share.cost    = n > 0 && average > 0.0 ? double(t) / double(n) / average : 0.0;
    share.samples = n;
    return share;
  };
  std::vector<PixelTimeShare> out;
  uint64_t                    restTicks = 0, restSamples = 0;
  for(const Slot& slot : order) {
    const PixelTimeShare kind = shareOf(slot.slot);
    if(out.size() < top && kind.kind != PixelTimeKind::Rest)
      out.push_back(line(kind, slot.ticks, slot.samples));
    else {
      restTicks += slot.ticks;
      restSamples += slot.samples;
    }
  }
  if(restSamples > 0)
    out.push_back(line({.kind = PixelTimeKind::Rest}, restTicks, restSamples));
  return out;
}

void PixelTimeSums::deinit() {
  if(m_alloc)
    for(Entry& entry : m_ring) {
      m_alloc->destroyBuffer(entry.buffer);
      entry.signal = kFree;
    }
  m_recording = -1;
}

VkDeviceAddress PixelTimeSums::begin(VkCommandBuffer cmd) {
  m_recording = -1;
  if(!m_alloc)
    return 0;
  for(size_t i = 0; i < m_ring.size(); ++i) {
    Entry& entry = m_ring[i];
    if(entry.signal != kFree)
      continue;
    if(!entry.buffer.buffer) {
      const VkResult r = m_alloc->createBuffer(
          entry.buffer, kSumsBytes,
          VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT,
          VMA_MEMORY_USAGE_AUTO, VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT);
      if(r != VK_SUCCESS) {
        LOGW("Display › Time: its sums could not be made (%s): the breakdown waits\n", string_VkResult(r));
        return 0;
      }
    }
    // cleared, then added to by the samples
    vkCmdFillBuffer(cmd, entry.buffer.buffer, 0, kSumsBytes, 0);
    nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                           VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    entry.signal = kNotSubmitted;
    m_recording  = int(i);
    return entry.buffer.address;
  }
  return 0;
}

void PixelTimeSums::end(VkCommandBuffer cmd) {
  if(m_recording < 0)
    return;
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_ACCESS_2_HOST_READ_BIT);
}

void PixelTimeSums::submitted(uint64_t signal) {
  if(m_recording >= 0)
    m_ring[size_t(m_recording)].signal = signal;
  m_recording = -1;
}

std::optional<PixelTimeReading> PixelTimeSums::poll(uint64_t completed) {
  // the newest done, and every one done freed
  int newest = -1;
  for(size_t i = 0; i < m_ring.size(); ++i) {
    const Entry& entry = m_ring[i];
    if(entry.signal == kFree || entry.signal == kNotSubmitted || entry.signal > completed)
      continue;
    if(newest < 0 || entry.signal > m_ring[size_t(newest)].signal)
      newest = int(i);
  }
  if(newest < 0)
    return std::nullopt;
  Entry& entry = m_ring[size_t(newest)];
  vmaInvalidateAllocation(*m_alloc, entry.buffer.allocation, 0, VK_WHOLE_SIZE);
  const auto*                     sums = reinterpret_cast<const uint32_t*>(entry.buffer.mapping);
  std::optional<PixelTimeReading> reading;
  if(sums)
    reading = readPixelTimes(std::span(sums, size_t(kSumsBytes / sizeof(uint32_t))));
  for(Entry& done : m_ring)
    if(done.signal != kFree && done.signal != kNotSubmitted && done.signal <= completed)
      done.signal = kFree;
  return reading;
}

}  // namespace fv::render
