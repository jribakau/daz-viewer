#pragma once

#include "engine/render/compute_pipeline.hpp"
#include "engine/render/shaders/gizmo.h"
#include "engine/scene/camera.hpp"
#include "engine/scene/gizmo.hpp"
#include "engine/scene/markers.hpp"

#include <nvvk/resources.hpp>
#include <vulkan/vulkan_core.h>

#include <span>
#include <string>
#include <vector>

namespace fv::render {

class Device;

/// The lines of `gizmo` across a picture of `extent` seen through `ray`, as the GPU draws them: each
/// handle in its colour, brighter and wider lit, fainter on a ring's far side; the turn under way and
/// the dot at its centre over them, in the order they are drawn (later on top), at most kGizmoMostLines
std::vector<shaderio::GizmoLineGpu> gizmoLinesGpu(const scene::Gizmo& gizmo, const scene::RayFrame& ray, VkExtent2D extent);

/// A marker's lines, as markerRunsGpu lays them out: a dispatch's, over its own pixels
struct MarkerRun {
  uint32_t   first = 0;  ///< its first line
  uint32_t   count = 0;  ///< how many lines it has
  glm::uvec2 origin{0};  ///< its first pixel
  glm::uvec2 end{0};     ///< the pixel past its last
};

/// The lines of `markers` across a picture of `extent` seen through `ray`, as the GPU draws them (into
/// `lines`, each in its marker's colour, at most kMostMarkerLines), and each marker's run of them over
/// the pixels it crosses; none for a marker off the picture
std::vector<MarkerRun> markerRunsGpu(std::span<const scene::Marker>       markers,
                                     const scene::RayFrame&               ray,
                                     VkExtent2D                           extent,
                                     std::vector<shaderio::GizmoLineGpu>& lines);

/// The most lines the markers are drawn as: a hundred cameras and lights and more; past it, a marker's
/// lines aren't drawn
inline constexpr uint32_t kMostMarkerLines = 4096;

/// The gizmo over the picture (shaders/gizmo.slang), on the render thread: a posed bone's rotate and move
/// handles, laid out across the picture each frame with the frame's camera and drawn over the pixels
/// they cross; and under it the cameras' and lights' markers (scene::Marker), the same way, a dispatch
/// over each marker's pixels. Drawn after a capture's copy, so a saved picture hasn't them; they don't
/// touch the light, so they never start the still over.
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
  /// Draws `markers` from the next frame on, under the gizmo, the later on top
  void setMarkers(std::vector<scene::Marker> markers) { m_markers = std::move(markers); }
  /// Records the gizmo over the picture, which it leaves as it found it: in
  /// VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, its writes visible to transfers
  void record(VkCommandBuffer cmd, const Inputs& in);

private:
  Device*                    m_device = nullptr;
  ComputePipeline            m_pipeline;
  nvvk::Buffer               m_lines;  ///< the lines a frame draws, written into the frame's commands
  scene::Gizmo               m_gizmo;
  nvvk::Buffer               m_markerLines;  ///< the markers' lines, likewise
  std::vector<scene::Marker> m_markers;

  /// Records the markers over the picture, as record() the gizmo
  void recordMarkers(VkCommandBuffer cmd, const Inputs& in);
  /// Records the gizmo over the picture
  void recordGizmo(VkCommandBuffer cmd, const Inputs& in);
};

}  // namespace fv::render
