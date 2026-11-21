#pragma once

#include "engine/render/compute_pipeline.hpp"
#include "engine/render/gpu_timer.hpp"

#include <vulkan/vulkan_core.h>

#include <cstdint>
#include <string>

namespace fv::render {

class Device;
class GpuScene;

/// Settles a scene's strand hair on the GPU over a few frames (shaders/strand_settle.h): a frame's
/// small steps of its settling strands, colliding with the scene through its TLAS (strand_settle.slang);
/// then, once, their ribbons drawn again into the scene's vertices (strand_ribbons.slang) and their
/// BLASes built anew, the TLAS over them, before the frame's path tracer reads them.
class StrandSettlePass {
public:
  StrandSettlePass()                                   = default;
  StrandSettlePass(const StrandSettlePass&)            = delete;
  StrandSettlePass& operator=(const StrandSettlePass&) = delete;
  ~StrandSettlePass() { deinit(); }

  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(Device& device);
  void                      deinit();

  /// Reads back the GPU's times of the frames done since the last call, without waiting
  void poll();
  /// Starts the times over, for a settle starting
  void resetTimes();
  /// Whether the GPU's time of drawing the settled strands has been read back since resetTimes()
  bool drawnTimed() const { return m_buildTimer.count() > 0; }
  /// The GPU's mean times since resetTimes(), for the log: a frame's steps, and the ribbons' and
  /// acceleration structures' building
  std::string times() const;

  /// Records `steps` small steps of `scene`'s settling strands, each `step` seconds, over its ground at
  /// `ground` (shaderio::kNoGround for none); with `draw`, then their ribbons and the acceleration
  /// structures built over them. With `reset`, the strands are first put back as drawn. `scene` must
  /// settle (GpuScene::settles).
  void record(VkCommandBuffer cmd, GpuScene& scene, uint32_t steps, float step, float ground, bool reset, bool draw);

private:
  ComputePipeline m_settle;
  ComputePipeline m_ribbons;
  GpuTimer        m_stepTimer, m_ribbonTimer, m_buildTimer;
};

}  // namespace fv::render
