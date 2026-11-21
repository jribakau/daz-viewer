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

/// Whether `material` stops every ray that meets it, so its parts skip the ray queries' alpha tests
/// (path_trace.slang): opaque, or its alpha whole wherever it can be read (no base colour texture, one
/// whose alpha is 1 throughout, or one left out), or at least its cut-off for a mask. Exporters mark
/// whole figures' materials BLEND at alpha 1.
/// @param slots where each of the scene's images is in the textures' set, -1 (shaderio::kNoTexture)
///              for one left out
[[nodiscard]] bool stopsEveryRay(const scene::Material& material, const scene::RenderScene& scene, std::span<const int32_t> slots);

/// The variance of a normal map's slopes along each axis, as the path tracer reads its texels (its
/// swizzle, z made from x and y for two channels): how steep its relief is, which shadows itself
/// toward grazing light (nvshaders' bumpShadowing; the old renderer's imageSlopeVariance). Measured
/// on a grid of texels, or BC blocks, over its finest level.
/// @return -1 for a format it can't read (the BSDF then guesses from the tilt alone)
[[nodiscard]] float normalSlopeVariance(const scene::Image& image);

/// A scene on the GPU: its vertices and triangles, the part table and materials the shaders read
/// through buffer addresses, its acceleration structures laid out by layOutBlases, and its materials'
/// textures in a set of their own (scene_textures.hpp).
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
    uint32_t textures          = 0;  ///< uploaded: one in a format the GPU can't sample is left out
    uint64_t textureBytes      = 0;  ///< their levels', as uploaded
    double   buildMs           = 0;  ///< from the build's start to the GPU finishing it
  };

  /// Bytes to write into one of the scene's buffers, at `offset`; or, with `image`, a level of one of
  /// its images, which the copier takes to VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL before its first copy
  /// into it
  struct Upload {
    VkBuffer                   buffer = VK_NULL_HANDLE;
    VkDeviceSize               offset = 0;
    std::span<const std::byte> bytes;
    VkImage                    image  = VK_NULL_HANDLE;
    uint32_t                   level  = 0;
    uint32_t                   levels = 0;   ///< the image's
    VkExtent2D                 extent = {};  ///< the level's
    VkExtent2D                 block  = {};  ///< its format's block, in texels: a copy splits the level by rows of them
    uint32_t                   blockBytes = 0;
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
  /// Its textures' set (scene_textures.hpp)
  VkDescriptorSet textureSet() const { return m_textureSet; }
  const Stats&    stats() const { return m_stats; }

private:
  struct Pending;  // what create() leaves for the copies and the builds, until built()

  nvvk::ResourceAllocator* m_alloc  = nullptr;
  VkDevice                 m_device = VK_NULL_HANDLE;
  nvvk::Buffer m_positions, m_normals, m_texCoords, m_tangents, m_indices, m_parts, m_materials, m_instances;
  std::vector<nvvk::Image>                 m_images;
  VkSampler                                m_sampler       = VK_NULL_HANDLE;
  VkDescriptorSetLayout                    m_textureLayout = VK_NULL_HANDLE;
  VkDescriptorPool                         m_texturePool   = VK_NULL_HANDLE;
  VkDescriptorSet                          m_textureSet    = VK_NULL_HANDLE;
  std::vector<nvvk::AccelerationStructure> m_blases;
  nvvk::AccelerationStructure              m_tlas;
  nvvk::Buffer                             m_scratch;  // the builds', until built()
  std::unique_ptr<Pending>                 m_pending;
  Stats                                    m_stats;
};

}  // namespace fv::render
