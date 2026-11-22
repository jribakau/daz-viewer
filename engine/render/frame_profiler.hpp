#pragma once

#include <vulkan/vulkan_core.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

namespace fv::render {

class Device;

/// The time each stretch of a frame takes, on the GPU (timestamp queries, read back without waiting
/// once the GPU has done the frame) and on the CPU recording it: the stats overlay's function times,
/// as the old renderer's profiler gave them. A ring of slots, a frame each; a frame whose slot comes
/// round before it was read is lost. Recorded on the render thread; times() may be read on any.
class FrameProfiler {
public:
  /// The stretches timed, the frame round them all
  enum class Section : uint8_t {
    Frame,          ///< everything the frame records
    Settle,         ///< dForce hair settling (StrandSettlePass)
    MovingTrace,    ///< the moving view's sample, traced for Ray Reconstruction
    MovingDenoise,  ///< and denoised and upscaled by its network
    StillSamples,   ///< the still's samples this frame (PathTracePass)
    StillDenoise,   ///< the still's denoiser (StillDenoiser)
    Develop,        ///< the light into the picture: bloom, local exposure, the tone map (DevelopPass)
    Capture,        ///< a capture's copy of the picture (CaptureReadback: Save Image's, the pixel readout's)
    Selection,      ///< picks and the selection's outline (SelectionPass)
    Present,        ///< the picture into the swapchain's image
    Count,
  };
  static constexpr size_t kSections = size_t(Section::Count);
  /// A section's name, as the stats overlay lists it
  static const char* name(Section section);

  /// The sections' times, smoothed over the frames read back: ms each
  struct Times {
    std::array<double, kSections> gpuMs{};
    std::array<double, kSections> cpuMs{};
    std::array<bool, kSections>   seen{};                ///< timed in a recent frame
    double                        lastFrameGpuMs = 0.0;  ///< the GPU's time over the last frame read back, as it was
  };

  /// What a section's smoothed time takes of each new frame's (an exponential moving average)
  static constexpr double kSmoothing = 0.1;
  /// Frames a section isn't timed in before it is no longer `seen`: the still's samples stop once it
  /// is done, the settle once the hair has
  static constexpr uint32_t kForgetAfterFrames = 30;

  FrameProfiler()                                = default;
  FrameProfiler(const FrameProfiler&)            = delete;
  FrameProfiler& operator=(const FrameProfiler&) = delete;
  ~FrameProfiler() { deinit(); }

  /// @return what went wrong, for the user; empty on success (a GPU whose queue keeps no time leaves
  /// the GPU's times at 0)
  [[nodiscard]] std::string init(const Device& device);
  void                      deinit();

  /// Starts a frame in the ring's next slot, and its Frame section
  void beginFrame(VkCommandBuffer cmd);
  /// Ends the frame's Frame section
  void endFrame(VkCommandBuffer cmd);
  /// Starts and ends a section of the frame begun; one begun twice a frame times its last
  void begin(VkCommandBuffer cmd, Section section);
  void end(VkCommandBuffer cmd, Section section);

  /// A section timed while it lives
  class Scope {
  public:
    Scope(FrameProfiler& profiler, VkCommandBuffer cmd, Section section)
        : m_profiler(profiler)
        , m_cmd(cmd)
        , m_section(section) {
      m_profiler.begin(m_cmd, m_section);
    }
    Scope(const Scope&)            = delete;
    Scope& operator=(const Scope&) = delete;
    ~Scope() { m_profiler.end(m_cmd, m_section); }

  private:
    FrameProfiler&  m_profiler;
    VkCommandBuffer m_cmd;
    Section         m_section;
  };
  [[nodiscard]] Scope scope(VkCommandBuffer cmd, Section section) { return Scope(*this, cmd, section); }

  /// Reads back the frames the GPU has done, without waiting
  void poll();
  /// The times so far; any thread
  Times times() const;

private:
  /// Slots in the ring: more than frames are ever in flight
  static constexpr uint32_t kSlots = 8;

  using Clock = std::chrono::steady_clock;
  struct Slot {
    bool                          pending = false;  ///< recorded, not yet read back
    uint32_t                      written = 0;      ///< the sections timed, a bit each
    std::array<double, kSections> cpuMs{};
  };

  /// Takes a section's time of a frame into the smoothed times, under m_mutex
  void take(size_t section, double gpuMs, double cpuMs);

  VkDevice                                 m_device    = VK_NULL_HANDLE;
  VkQueryPool                              m_pool      = VK_NULL_HANDLE;  // two timestamps a section a slot
  double                                   m_msPerTick = 0.0;
  uint64_t                                 m_tickMask  = 0;
  uint32_t                                 m_slot      = 0;      // the frame's
  bool                                     m_inFrame   = false;  // between beginFrame and endFrame
  std::array<Slot, kSlots>                 m_slots{};
  std::array<Clock::time_point, kSections> m_cpuBegan{};
  std::array<uint32_t, kSections>          m_unseenFor{};  // frames read back since each was last timed
  mutable std::mutex                       m_mutex;
  Times                                    m_times;  // under m_mutex
};

}  // namespace fv::render
