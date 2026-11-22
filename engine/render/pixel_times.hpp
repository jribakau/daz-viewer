#pragma once

#include <nvvk/resources.hpp>
#include <vulkan/vulkan_core.h>

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace nvvk {
class ResourceAllocator;
}

namespace fv::render {

/// What a part of Display › Time's breakdown is: what the pixels whose time it sums met first
enum class PixelTimeKind : uint8_t {
  Sky,     ///< nothing: the background
  Ground,  ///< the ground
  Prop,    ///< a prop (PixelTimeShare::prop)
  Rest,    ///< props past the slots, and the parts past the breakdown's first
};

/// One line of Display › Time's breakdown: its share of the frame's time, and its samples' cost against
/// the frame's average sample (2: twice as slow)
struct PixelTimeShare {
  PixelTimeKind kind    = PixelTimeKind::Rest;
  uint32_t      prop    = 0;    ///< Prop: the document's (GpuPart::prop)
  double        share   = 0.0;  ///< of the frame's time, 0 to 1
  double        cost    = 0.0;  ///< its samples' average time over the frame's average sample's
  uint64_t      samples = 0;    ///< the samples it sums: its pixels' this frame

  bool operator==(const PixelTimeShare&) const = default;
};

/// A frame's sums of Display › Time (shaders/display_modes.h's slots) as read back: the clock's ticks and
/// the samples, by what each pixel's camera ray met first (the old renderer's pixel_time::Reading)
struct PixelTimeReading {
  struct Slot {
    uint32_t slot    = 0;  ///< kPixelTimeSky ... kPixelTimeProp plus a prop's id
    uint64_t ticks   = 0;  ///< the clock's
    uint64_t samples = 0;
  };
  uint64_t          ticks   = 0;  ///< every slot's
  uint64_t          samples = 0;
  std::vector<Slot> taken;  ///< the slots that took a sample, in slot order

  /// One over the average ticks a pixel's sample took (PathFrame::pixelTimeScale); 0 with nothing summed
  float scale() const { return ticks > 0 ? float(double(samples) / double(ticks)) : 0.0f; }
  /// The breakdown: its slots by share, the largest first, the first `top` of them; the rest summed into
  /// one more line (none when nothing is left over), with the props past the slots
  std::vector<PixelTimeShare> shares(size_t top) const;
};

/// The sums as a frame leaves them, shaderio::kPixelTimeWords a slot
PixelTimeReading readPixelTimes(std::span<const uint32_t> sums);

/// Display › Time's sums on the GPU: a small ring of host-visible buffers, one a frame in flight, each
/// cleared by the frame it goes with and read once the frame timeline says that frame is done, never
/// waited for. A frame that finds every buffer still in flight sums nothing.
class PixelTimeSums {
public:
  /// The slots a frame's sums have room for: props with ids past them sum into shaderio::kPixelTimeOther's
  static constexpr uint32_t kSlots = 1024;
  /// Buffers in the ring: as many frames in flight as a swapchain keeps, and one more
  static constexpr size_t kRing = 4;

  PixelTimeSums()                                = default;
  PixelTimeSums(const PixelTimeSums&)            = delete;
  PixelTimeSums& operator=(const PixelTimeSums&) = delete;
  ~PixelTimeSums() { deinit(); }

  /// Makes nothing yet: its buffers come with the first frame that sums, from `alloc`, which outlives it
  void init(nvvk::ResourceAllocator& alloc) { m_alloc = &alloc; }
  /// Frees its buffers; no frame in flight may still write them
  void deinit();

  /// The sums this frame's samples add to, cleared in `cmd` first: their address, 0 when there is no free
  /// buffer (or none could be made)
  VkDeviceAddress begin(VkCommandBuffer cmd);
  /// After the frame's samples: their sums seen by the host once the frame is done
  void end(VkCommandBuffer cmd);
  /// The frame begun is submitted, done when the frame timeline reaches `signal`
  void submitted(uint64_t signal);
  /// The newest reading of the frames done by `completed` on the frame timeline; none new
  std::optional<PixelTimeReading> poll(uint64_t completed);

private:
  static constexpr uint64_t kFree         = 0;  ///< a buffer no frame has
  static constexpr uint64_t kNotSubmitted = std::numeric_limits<uint64_t>::max();

  struct Entry {
    nvvk::Buffer buffer;
    uint64_t     signal = kFree;  ///< the frame's it went with; kNotSubmitted while it is recorded
  };
  nvvk::ResourceAllocator* m_alloc = nullptr;
  std::array<Entry, kRing> m_ring;
  int                      m_recording = -1;  ///< the entry begun this frame
};

}  // namespace fv::render
