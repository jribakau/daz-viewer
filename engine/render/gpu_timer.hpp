#pragma once

#include <vulkan/vulkan_core.h>

#include <array>
#include <cstdint>
#include <string>

namespace fv::render {

class Device;

/// Times one stretch of the frames it is recorded into, by the GPU's own clock (timestamp queries):
/// a ring of slots, each read back without waiting once the GPU has done that frame (poll). A GPU
/// whose queue keeps no time leaves it silent.
class GpuTimer {
public:
  GpuTimer()                           = default;
  GpuTimer(const GpuTimer&)            = delete;
  GpuTimer& operator=(const GpuTimer&) = delete;
  ~GpuTimer() { deinit(); }

  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(const Device& device);
  void                      deinit();

  /// Starts a stretch in the next slot of the ring, recorded into `cmd`
  void begin(VkCommandBuffer cmd);
  /// Ends the stretch begin() started, once everything recorded before it is done
  void end(VkCommandBuffer cmd);
  /// Reads back every stretch the GPU has done since the last poll, without waiting
  void poll();

  /// The last stretch read back, ms; 0 before one
  double lastMs() const { return m_lastMs; }
  /// The stretches read back since resetTotal(), and their sum in ms
  uint32_t count() const { return m_count; }
  double   totalMs() const { return m_totalMs; }
  void     resetTotal() {
    m_count   = 0;
    m_totalMs = 0.0;
  }

private:
  /// Slots in the ring: more than frames are ever in flight, so a slot is done before it comes round
  static constexpr uint32_t kSlots = 8;

  VkDevice                 m_device    = VK_NULL_HANDLE;
  VkQueryPool              m_pool      = VK_NULL_HANDLE;  // two timestamps a slot
  double                   m_msPerTick = 0.0;
  uint64_t                 m_tickMask  = 0;  // the bits of a timestamp the queue keeps
  uint32_t                 m_next      = 0;  // the slot begin() takes
  std::array<bool, kSlots> m_pending{};      // recorded and not yet read back
  double                   m_lastMs  = 0.0;
  double                   m_totalMs = 0.0;
  uint32_t                 m_count   = 0;
};

}  // namespace fv::render
