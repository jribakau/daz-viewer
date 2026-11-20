#pragma once

#include "engine/scene/scene.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace fv::render {

class Device;

/// A scene on the GPU: its vertices and triangles, the part table and materials the shaders read
/// through buffer addresses, and its acceleration structures laid out by layOutBlases.
///
/// Made in steps, so the caller decides how the data travels and on which queue and thread the work
/// runs (SceneBuilder): create() makes the buffers and lists what goes into them, the caller copies
/// that in, recordBuilds() records the builds, and built() follows once they have run. Built whole
/// for now; an editor's incremental updates come with the scene store's port.
class GpuScene {
public:
  struct Stats {
    uint64_t triangles         = 0;  ///< as traced: a part placed twice counts twice
    uint32_t parts             = 0;
    uint32_t blases            = 0;
    uint32_t instances         = 0;
    uint64_t accelerationBytes = 0;  ///< the BLASes' and the TLAS's memory
    double   buildMs           = 0;  ///< from the build's start to the GPU finishing it
  };

  /// Bytes to write into one of the scene's buffers, at `offset`
  struct Upload {
    VkBuffer                   buffer = VK_NULL_HANDLE;
    VkDeviceSize               offset = 0;
    std::span<const std::byte> bytes;
  };

  GpuScene();
  GpuScene(const GpuScene&)            = delete;
  GpuScene& operator=(const GpuScene&) = delete;
  ~GpuScene();

  /// Makes the scene's buffers and acceleration structures, and lists in `uploads` what must be
  /// copied into them before the builds run: the parts' geometry, which points into `scene` (it must
  /// live until then), and the tables, which point into this object (until built()).
  /// @return what went wrong, for the user; empty on success, with nothing left made on a failure
  [[nodiscard]] std::string create(const Device&             device,
                                   nvvk::ResourceAllocator&  alloc,
                                   const scene::RenderScene& scene,
                                   std::vector<Upload>&      uploads);
  /// Records every BLAS's and the TLAS's build into `cmd`, which runs after the copies of the uploads
  /// on the same queue
  void recordBuilds(VkCommandBuffer cmd);
  /// The builds have run: frees what only they needed
  void built(double buildMs);
  /// Frees everything; the GPU must be done with it.
  void destroy();

  bool                       empty() const { return m_tlas.accel == VK_NULL_HANDLE; }
  VkAccelerationStructureKHR tlas() const { return m_tlas.accel; }
  VkDeviceAddress            partTable() const { return m_parts.address; }
  VkDeviceAddress            materials() const { return m_materials.address; }
  const Stats&               stats() const { return m_stats; }

private:
  struct Pending;  // what create() leaves for the copies and the builds, until built()

  nvvk::ResourceAllocator*                 m_alloc = nullptr;
  nvvk::Buffer                             m_positions, m_normals, m_indices, m_parts, m_materials, m_instances;
  std::vector<nvvk::AccelerationStructure> m_blases;
  nvvk::AccelerationStructure              m_tlas;
  nvvk::Buffer                             m_scratch;  // the builds', until built()
  std::unique_ptr<Pending>                 m_pending;
  Stats                                    m_stats;
};

}  // namespace fv::render
