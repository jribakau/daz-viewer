#pragma once

#include "engine/render/compute_pipeline.hpp"
#include "engine/render/shaders/gizmo.h"
#include "engine/scene/camera.hpp"
#include "engine/scene/gizmo.hpp"

#include <nvvk/resources.hpp>
#include <vulkan/vulkan_core.h>

#include <string>
#include <vector>

namespace fv::render {

class Device;

/// The lines of `gizmo` across a picture of `extent` seen through `ray`, as the GPU draws them: each
/// handle in its colour, brighter and wider lit, fainter on a ring's far side; the turn under way and
/// the dot at its centre over them, in the order they are drawn (later on top), at most kGizmoMostLines
std::vector<shaderio::GizmoLineGpu> gizmoLinesGpu(const scene::Gizmo& gizmo, const scene::RayFrame& ray, VkExtent2D extent);

/// The gizmo over the picture (shaders/gizmo.slang), on the render thread: a posed bone's rotate and move
/// handles, laid out across the picture each frame with the frame's camera and drawn over the pixels
/// they cross. Drawn after a capture's copy, so a saved picture hasn't it; it doesn't touch the light,
/// so it never starts the still over.
class GizmoPass {
public:
  /// What a frame's pass draws over
  struct Inputs {
    scene::RayFrame ray;  ///< the camera, as the path tracer's for a picture `extent`'s size
    VkExtent2D      extent      = {};
    VkImage         picture     = VK_NULL_HANDLE;  ///< RGBA16F, in VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
    VkImageView     pictureView = VK_NULL_HANDLE;
  };

  GizmoPass()                            = default;
  GizmoPass(const GizmoPass&)            = delete;
  GizmoPass& operator=(const GizmoPass&) = delete;
  ~GizmoPass() { deinit(); }

  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(Device& device);
  /// Frees what it holds, the GPU done with it
  void deinit();

  /// Draws `gizmo` from the next frame on; one not shown: none
  void set(scene::Gizmo gizmo) { m_gizmo = std::move(gizmo); }
  /// Records the gizmo over the picture, which it leaves as it found it: in
  /// VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, its writes visible to transfers
  void record(VkCommandBuffer cmd, const Inputs& in);

private:
  Device*         m_device = nullptr;
  ComputePipeline m_pipeline;
  nvvk::Buffer    m_lines;  ///< the lines a frame draws, written into the frame's commands
  scene::Gizmo    m_gizmo;
};

}  // namespace fv::render
