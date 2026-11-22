#pragma once

#include "engine/render/blas_layout.hpp"
#include "engine/render/shaders/strand_settle.h"
#include "engine/scene/scene.hpp"

#include <nvvk/acceleration_structures.hpp>
#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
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
/// for now, but for its textures, which a scene built after it with the same images takes as they are
/// (an edit that moves props): an editor's incremental updates come with the scene store's port.
class GpuScene {
public:
  /// Its materials' images on the GPU and the set they are read through: shared by the scenes that
  /// read them, and freed with the last
  struct Textures;

  struct Stats {
    uint64_t triangles         = 0;  ///< as traced: a part placed twice counts twice
    uint32_t parts             = 0;
    uint32_t blases            = 0;
    uint32_t instances         = 0;
    uint64_t accelerationBytes = 0;  ///< the BLASes' and the TLAS's memory
    uint32_t textures          = 0;  ///< uploaded: one in a format the GPU can't sample is left out
    uint64_t textureBytes      = 0;  ///< their levels', as uploaded
    uint32_t lights            = 0;
    uint32_t emitters          = 0;  ///< emitting triangles, as placed
    uint32_t settlingStrands   = 0;  ///< strands that settle (guides; the hairs grown about them follow)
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
  /// @param reuse the textures of a scene built before (textures()), taken in place of its own where
  ///              they hold every one of `scene`'s images; none to make its own
  /// @return what went wrong, for the user; empty on success, with nothing left made on a failure
  [[nodiscard]] std::string create(const Device&                   device,
                                   nvvk::ResourceAllocator&        alloc,
                                   const scene::RenderScene&       scene,
                                   std::vector<Upload>&            uploads,
                                   std::shared_ptr<const Textures> reuse = {});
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
  /// Its lights and emitting triangles (scene_lights.hpp): 0 and none where it has none
  VkDeviceAddress lights() const { return m_lights.address; }
  uint32_t        lightCount() const { return m_lightCount; }
  VkDeviceAddress emitters() const { return m_emitters.address; }
  uint32_t        emitterCount() const { return m_emitterCount; }
  VkDeviceAddress instanceEmitters() const { return m_instanceEmitters.address; }
  /// Its lights' photometric webs (SceneLights::profiles): 0 where none has one
  VkDeviceAddress lightProfiles() const { return m_lightProfiles.address; }
  /// Its textures' set (scene_textures.hpp)
  VkDescriptorSet textureSet() const;
  /// Its textures, for a scene built after it to take (create's `reuse`)
  std::shared_ptr<const Textures> textures() const { return m_textures; }
  const Stats&                    stats() const { return m_stats; }
  /// What placed the part `instance`'s geometry `geometry` draws (a ray query's hit), for a pick; none
  /// past the scene's
  std::optional<HitOwner> ownerOf(uint32_t instance, uint32_t geometry) const {
    return m_hitOwners.at(instance, geometry);
  }

  /// Whether it has strand hair that settles (RenderScene::settling): its points, the cage its ribbons
  /// are drawn over, and BLASes of their own built again once it has settled (StrandSettlePass)
  bool settles() const { return m_settleChains > 0; }
  /// What the settle's step reads, but for the step's own (steps, step, ground)
  shaderio::SettlePush settlePush() const;
  /// What the ribbons' pass reads
  shaderio::RibbonPush ribbonPush() const;
  /// Records the settling strands put back as drawn: their points, still, and their cage. The ribbons
  /// are then drawn again and the BLASes built (recordSettleBuild) by the caller.
  void recordSettleReset(VkCommandBuffer cmd);
  /// Records the settling strands' BLASes built anew over the ribbons as they stand, and the TLAS over
  /// them, after the ribbons' writes; the path tracer may read them after it
  void recordSettleBuild(VkCommandBuffer cmd);

private:
  struct Pending;  // what create() leaves for the copies and the builds, until built()

  /// The settle's buffers, for a pass over them all
  std::vector<nvvk::Buffer*> settleBuffers();

  nvvk::ResourceAllocator* m_alloc  = nullptr;
  VkDevice                 m_device = VK_NULL_HANDLE;
  nvvk::Buffer m_positions, m_normals, m_texCoords, m_tangents, m_indices, m_parts, m_materials, m_instances;
  nvvk::Buffer m_lights, m_emitters, m_instanceEmitters;
  nvvk::Buffer m_lightProfiles;
  uint32_t     m_lightCount = 0, m_emitterCount = 0;
  std::shared_ptr<const Textures>          m_textures;
  bool                                     m_madeTextures = false;  // its own, which its build makes readable
  std::vector<nvvk::AccelerationStructure> m_blases;
  nvvk::AccelerationStructure              m_tlas;
  nvvk::Buffer                             m_scratch;  // the builds', until built(); kept for a settle's
  // the strand settle's tables (strand_settle.hpp), what puts them back as drawn, and what builds
  // its BLASes again: each settling BLAS's build and the TLAS's, kept past built()
  nvvk::Buffer m_settleChainBuffer, m_settleDynamics, m_settlePosition, m_settlePrevious, m_settleInitial, m_settleRest,
      m_settleCageOf, m_settleCage, m_settleRestCage, m_ribbonStrands, m_ribbonSets, m_ribbonPointCage,
      m_ribbonHalfWidth, m_ribbonShift;
  uint32_t                                                               m_settleChains = 0, m_ribbonStrandCount = 0;
  std::vector<std::pair<uint32_t, nvvk::AccelerationStructureBuildData>> m_settleBlasBuilds;  // (BLAS, its build)
  nvvk::AccelerationStructureBuildData m_tlasBuild{.asType = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR};
  std::unique_ptr<Pending>             m_pending;
  HitOwners                            m_hitOwners;  // each instance's geometries' owners, for a pick
  Stats                                m_stats;
};

}  // namespace fv::render
