#pragma once

#include "engine/render/compute_pipeline.hpp"
#include "engine/render/gpu_timer.hpp"

#include <vulkan/vulkan_core.h>

#include <array>
#include <cstdint>
#include <string>

namespace fv::render {

class Device;
class GpuScene;

/// Settles a scene's strand hair on the GPU over a few frames (shaders/strand_settle.h): a frame's
/// small steps of its settling strands, colliding with the scene through its TLAS (strand_settle.slang);
/// then, once, their ribbons drawn again into the scene's vertices (strand_ribbons.slang) and their
/// BLASes built anew, the TLAS over them, before the frame's path tracer reads them. Drawn as it moves
/// (Draw::Live), every frame draws a share of its strands, wider, and builds BLASes of that share alone.
class StrandSettlePass {
public:
  /// What a frame draws of the settling hair, after its steps
  enum class Draw {
    None,  ///< nothing: its steps alone, out of sight
    Live,  ///< its live hair (GpuScene::settlesLive): a share of its strands, and their own BLASes built anew
    Full,  ///< every strand, and the sets' own BLASes built anew
  };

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
  /// `ground` (shaderio::kNoGround for none); then what `draw` says of their ribbons, and the
  /// acceleration structures built over them. With `reset`, the strands are first put back as drawn.
  /// `scene` must settle (GpuScene::settles).
  /// @return what it drew: Draw::None for Draw::Live where the live hair's BLASes or their scratch don't
  ///         fit in GPU memory (GpuScene::makeLiveHair), its ribbons left as they were
  Draw record(VkCommandBuffer cmd, GpuScene& scene, uint32_t steps, float step, float ground, bool reset, Draw draw);

private:
  ComputePipeline m_settle;
  ComputePipeline m_ribbons;
  GpuTimer        m_stepTimer, m_ribbonTimer, m_buildTimer;
  GpuTimer m_liveRibbonTimer, m_liveBuildTimer;  ///< a live frame's ribbons, and its BLASes' and the TLAS's builds

  /// Every timer, for a pass over them all
  auto timers() {
    return std::array{&m_stepTimer, &m_ribbonTimer, &m_buildTimer, &m_liveRibbonTimer, &m_liveBuildTimer};
  }
};

}  // namespace fv::render
