#pragma once

#include "engine/scene/scene.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>
#include <nvvk/staging.hpp>

#include <string>
#include <vector>

namespace fv::render {

class Device;

/// A scene on the GPU: its vertices and triangles, the part table and materials the shaders read
/// through buffer addresses, and its acceleration structures laid out by layOutBlases.
///
/// Made in two steps, so the caller decides which queue and thread the work runs on (SceneBuilder):
/// create() records the upload and the builds, built() follows once they have run. Built whole for
/// now; an editor's incremental updates come with the scene store's port.
class GpuScene {
public:
  struct Stats {
    uint64_t triangles         = 0;  ///< as traced: a part placed twice counts twice
    uint32_t parts             = 0;
    uint32_t blases            = 0;
    uint32_t instances         = 0;
    uint64_t accelerationBytes = 0;  ///< the BLASes' and the TLAS's memory
    double   buildMs           = 0;  ///< from create() to the GPU finishing the builds
  };

  GpuScene()                           = default;
  GpuScene(const GpuScene&)            = delete;
  GpuScene& operator=(const GpuScene&) = delete;
  ~GpuScene();

  /// Makes the scene's buffers and acceleration structures, and records into `cmd` their upload from
  /// `uploader`'s staging and the builds. The staging must live until `cmd` has run.
  /// @return what went wrong, for the user; empty on success (on a failure nothing is left made, and
  /// what was appended to `uploader` is the caller's to cancel)
  std::string create(const Device&            device,
                     nvvk::ResourceAllocator& alloc,
                     nvvk::StagingUploader&   uploader,
                     VkCommandBuffer          cmd,
                     const scene::Scene&      scene);
  /// The commands create() recorded have run: frees what only the builds needed
  void built(double buildMs);
  /// Frees everything; the GPU must be done with it.
  void destroy();

  bool                       empty() const { return m_tlas.accel == VK_NULL_HANDLE; }
  VkAccelerationStructureKHR tlas() const { return m_tlas.accel; }
  VkDeviceAddress            partTable() const { return m_parts.address; }
  VkDeviceAddress            materials() const { return m_materials.address; }
  const Stats&               stats() const { return m_stats; }

private:
  nvvk::ResourceAllocator*                 m_alloc = nullptr;
  nvvk::Buffer                             m_positions, m_normals, m_indices, m_parts, m_materials, m_instances;
  std::vector<nvvk::AccelerationStructure> m_blases;
  nvvk::AccelerationStructure              m_tlas;
  nvvk::Buffer                             m_scratch;  // the builds', until built()
  Stats                                    m_stats;
};

}  // namespace fv::render
