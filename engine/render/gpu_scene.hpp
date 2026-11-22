#pragma once

#include "engine/render/blas_layout.hpp"
#include "engine/render/memory_budget.hpp"
#include "engine/render/shaders/strand_settle.h"
#include "engine/render/weather.hpp"
#include "engine/scene/scene.hpp"
#include "engine/scene/world_draw.hpp"

#include <nvvk/acceleration_structures.hpp>
#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <set>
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

/// A version of a scene on the GPU: its vertex sets and triangles (a buffer each), the part table and
/// materials the shaders read through buffer addresses, its acceleration structures laid out by
/// layOutBlases, and its materials' textures in a set of their own (scene_textures.hpp).
///
/// A version is made on the one drawn before it (plan's `drawn`) and shares with it, by the objects the
/// scene shares (scene::RenderScene's vertex sets and parts' indices), whatever didn't change: a vertex
/// set's buffer, a BLAS, an image, the settling hair and how far it settled. Only the rest is made: a prop
/// moved writes its instances and the TLAS again; a material edited, the material table and the images
/// that are new; a figure posed, the sets that moved and their BLASes, refitted while a drag goes on
/// (built to be refitted on its first step) and built again, compacted and refittable still, by a polish
/// once it stops (plan's `polish`), which a later drag refits from its first step. Each version's tables are its own, so the version drawn is never written while a
/// frame reads it: the GPU holds what changed twice, never two scenes. What the props kept hidden drew
/// (scene::RenderScene::hidden) is kept beside it, for when they are shown again (Hidden).
///
/// Made in steps, so the caller decides how the data travels, on which queue and thread the work runs
/// and whether there is room for it (SceneBuilder): plan() works out everything it takes without making
/// any of it (need()), create() makes the buffers and lists what goes into them, the caller copies that
/// in, build() builds its new BLASes, and built() follows. The TLAS is built over them by the frame that
/// first draws it (recordTlasBuild), on the render thread: the settling hair a version shares is built
/// again there too.
class GpuScene {
public:
  /// Its materials' images on the GPU and the set they are read through: each image shared by the
  /// versions that read it, and freed with the last
  struct Textures;
  /// A vertex set on the GPU with the triangles of the parts that index it
  struct Geometry;
  /// A BLAS over geometries
  struct Blas;
  /// Settling strand hair's tables and BLASes, and how far it has settled
  struct Settle;
  /// What versions made of the props now hidden (scene::RenderScene::hidden) and the one made last doesn't
  /// draw: their vertex sets, BLASes and images, kept by the builder for when they are shown again, and let
  /// go first when memory runs short (the old renderer's letGoHidden)
  struct Hidden;

  struct Stats {
    uint64_t triangles         = 0;  ///< as traced: a part placed twice counts twice
    uint32_t parts             = 0;
    uint32_t blases            = 0;
    uint32_t instances         = 0;
    uint64_t accelerationBytes = 0;  ///< the BLASes' and the TLAS's memory, as kept: compacted
    uint32_t compactedBlases   = 0;  ///< the BLASes compacted by this build
    uint64_t compactedFrom     = 0;  ///< the compacted BLASes' bytes as built
    uint64_t compactedTo       = 0;  ///< and once compacted
    uint32_t compactBatches    = 0;  ///< the batches they were built and compacted in
    double   compactMs         = 0;  ///< the build's time spent compacting them: the copies and their waits
    uint32_t textures          = 0;  ///< uploaded: one in a format the GPU can't sample is left out
    uint64_t textureBytes      = 0;  ///< their levels', as uploaded
    uint32_t lights            = 0;
    uint32_t emitters          = 0;  ///< emitting triangles, as placed
    uint32_t settlingStrands   = 0;  ///< strands that settle (guides; the hairs grown about them follow)
    double   buildMs           = 0;  ///< from the build's start to the GPU finishing it
    // what it shares with the version drawn before it, and what it made
    bool     incremental   = false;  ///< made on the version before, sharing what didn't change
    uint32_t geometries    = 0;      ///< vertex sets on the GPU
    uint32_t newGeometries = 0;      ///< of those, uploaded for it
    uint64_t uploadedBytes = 0;      ///< its new vertex sets' and its tables' bytes, copied up
    uint32_t builtBlases   = 0;      ///< BLASes built for it, compacted or to be refitted
    uint32_t refitBlases   = 0;      ///< refitted from the version before's
    uint32_t keptBlases    = 0;      ///< shared with the version before
    uint32_t newTextures   = 0;      ///< images uploaded for it
    uint32_t hiddenKept    = 0;      ///< vertex sets of the props hidden, kept beside it (Hidden)

    /// What it shared and made, in a few words for the log: none for a version made whole
    std::string update() const;
  };

  /// What changed from the version drawn before it, for the renderer to keep what still holds
  struct Change {
    /// It draws what the version before drew (a polish: its BLASes built again, compacted): the still
    /// and Ray Reconstruction's history go on
    bool samePicture = false;
    /// Its settling hair is the version before's, and nothing it collides with moved: it stays as far
    /// as it settled; otherwise the hair is put back as drawn and settles anew
    bool settleKept = false;
    /// It draws what the version before drew but for a planet's ground, streamed in another cut (every
    /// prop's instance where it stood, the materials, their images, the lights and the skin's water the same): the still
    /// starts over, and Ray Reconstruction's history goes on, as it does when a light moves
    bool groundStreamed = false;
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

  /// Records commands into `cmd`
  /// @return a failure, which drops the commands unsubmitted
  using Record = std::function<VkResult(VkCommandBuffer cmd)>;
  /// Runs what `record` records on the GPU, after what ran before it on the same queue, and returns once
  /// it has run (SceneBuilder's)
  using Run = std::function<VkResult(const Record& record)>;

  GpuScene();
  GpuScene(const GpuScene&)            = delete;
  GpuScene& operator=(const GpuScene&) = delete;
  ~GpuScene();

  /// Works out everything the scene takes on the GPU without making any of it, and what that needs
  /// (need()): what it shares with `drawn`, what it makes, the acceleration structures' sizes, the tables.
  /// `scene` must live until built().
  /// @param drawn  the version drawn, whose vertex sets, BLASes, images and settling hair it shares where
  ///               they are the scene's; none to make every one
  /// @param reuse  the textures of a version built before (textures()), taken whole where they hold every
  ///               one of `scene`'s images and `drawn` has none that do
  /// @param polish built for `drawn`'s scene again: its BLASes built to be refitted (a drag's) are built
  ///               anew, compacted, and the rest shared; it draws what `drawn` drew
  /// @param hidden what the props hidden kept (keptHidden() of the version made before), shared as
  ///               `drawn`'s is where a prop is shown again
  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string plan(const Device&                   device,
                                 const scene::RenderScene&       scene,
                                 std::shared_ptr<const GpuScene> drawn  = {},
                                 std::shared_ptr<const Textures> reuse  = {},
                                 bool                            polish = false,
                                 std::shared_ptr<const Hidden>   hidden = {});
  /// What plan() worked out the scene takes at most while it is built: what it makes, not what it shares
  const MemoryNeed& need() const;
  /// Whether plan() took a version before's textures whole rather than make a set of its own
  bool takesTextures() const;
  /// What plan() worked out the props hidden keep once it is made, of what `drawn` and `hidden` held (none
  /// for a scene that hides none): for the builder to hold until the next version; until built()
  std::shared_ptr<const Hidden> keptHidden() const;
  /// What the props hidden keep with no version made (an empty scene: every prop hidden), of what `drawn`
  /// and `before` held
  static std::shared_ptr<const Hidden> keepHidden(const scene::RenderScene& scene, const GpuScene* drawn, const Hidden* before);
  /// Makes the buffers, the images and the acceleration structures plan() worked out, but for the
  /// BLASes build() compacts, and lists in `uploads` what must be copied into them before the builds
  /// run: the new vertex sets' geometry, which points into the scene (it must live until then), and the
  /// tables, which point into this object (until built()).
  /// @return what went wrong, for the user; empty on success, with nothing left made on a failure
  [[nodiscard]] std::string create(nvvk::ResourceAllocator& alloc, std::vector<Upload>& uploads);
  /// Builds its new BLASes through `run`, once the uploads are copied in: those that never build again
  /// in batches, each compacted before the next; those an edit may refit, and the refits, then; and takes
  /// the new images in for the path tracer to read. The TLAS is the frame's (recordTlasBuild).
  /// @return what went wrong, for the user; empty on success (the caller frees what is made on a failure)
  [[nodiscard]] std::string build(const Run& run);
  /// The builds have run: frees what only they needed
  void built(double buildMs);
  /// Frees everything it holds alone, and lets go of what it shares; the GPU must be done with it.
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
  /// Where its lamps stand (its lights but the directional ones), which the haze's sphere reaches
  const std::vector<glm::vec3>& lamps() const { return m_lamps; }
  /// Its skin's water (RenderScene::water) on the GPU, as the path tracer's weather points at it; none without
  WaterAddresses water() const;
  /// Its textures' set (scene_textures.hpp)
  VkDescriptorSet textureSet() const;
  /// The planet it stands on (scene::RenderScene::world): what the frames draw of it beyond its parts; none
  const std::shared_ptr<const scene::WorldDraw>& world() const { return m_world; }
  /// Its textures, for a scene built after it to take (plan's `reuse`)
  std::shared_ptr<const Textures> textures() const { return m_textures; }
  /// The GPU memory its textures hold, bytes (shared with the scenes that take them)
  uint64_t textureMemoryBytes() const;
  /// The GPU memory `textures` hold, bytes
  static uint64_t memoryOf(const Textures& textures);
  /// The GPU memory it holds, bytes: its buffers and acceleration structures, those it shares too, not
  /// its textures
  uint64_t memoryBytes() const;
  /// Adds to `bytes` the GPU memory it holds, its textures' too, each piece once however many of the
  /// versions counted share it (`seen`)
  void countMemory(std::set<const void*>& seen, uint64_t& bytes) const;
  /// Adds to `bytes` the GPU memory `textures`' images hold, each once (`seen`)
  static void countTextureMemory(const Textures& textures, std::set<const void*>& seen, uint64_t& bytes);
  /// Adds to `bytes` the GPU memory `hidden` holds, each piece once (`seen`)
  static void countHiddenMemory(const Hidden& hidden, std::set<const void*>& seen, uint64_t& bytes);
  /// Puts in `seen` (countMemory's) each piece it shares with the versions before, planned or made: what
  /// freeing those leaves held
  void         markShared(std::set<const void*>& seen) const;
  const Stats& stats() const { return m_stats; }
  /// What changed from the version drawn before it (plan's `drawn`)
  const Change& change() const { return m_change; }
  /// Whether it has BLASes built to be refitted (an edit's, in a drag), which a polish builds again,
  /// compacted, once the edits stop
  bool polishable() const;
  /// What placed the part `instance`'s geometry `geometry` draws (a ray query's hit), for a pick; none
  /// past the scene's
  std::optional<HitOwner> ownerOf(uint32_t instance, uint32_t geometry) const {
    return m_hitOwners.at(instance, geometry);
  }

  /// Records its TLAS built over its instances, each BLAS where it stands now: on the render thread,
  /// before anything reads it the first frame it is drawn (its first is built there, after the version
  /// before's last frame, so its settling hair isn't built again meanwhile), and again after its settling
  /// BLASes move (recordSettleBuild, compactSettled)
  void recordTlasBuild(VkCommandBuffer cmd);
  /// Whether its TLAS has been recorded built
  bool tlasBuilt() const { return m_tlasBuilt; }

  /// Whether it has strand hair that settles (RenderScene::settling): its points, the cage its ribbons
  /// are drawn over, and BLASes of their own built again once it has settled (StrandSettlePass)
  bool settles() const { return m_settle != nullptr; }
  /// Whether its settling hair's BLASes are built. The build builds them where every settling set's
  /// vertices are new; else the first frame that draws it, as those buffers may hold another settle's
  /// ribbons, which the frames write: it puts them back as styled first (StrandSettlePass::record).
  bool settleBuilt() const;
  /// Whether its settling hair is drawn as styled (its ribbons as its strands are styled), not as it settled:
  /// shared with the versions that share the hair; the render thread's
  bool drawnStyled() const;
  /// Its settling hair was drawn as styled (`styled`: put back), or as it settled
  void setDrawnStyled(bool styled);
  /// What the settle's step reads, but for the step's own (steps, step, ground)
  shaderio::SettlePush settlePush() const;
  /// How many settling strand sets it draws ribbons for, each a dispatch (ribbonPush)
  uint32_t ribbonSets() const;
  /// What the ribbons' pass reads for settling set `set`, drawn into its own vertex set's buffer
  shaderio::RibbonPush ribbonPush(uint32_t set) const;
  /// Whether its settling hair can be drawn while it moves (its live hair): a share of each set's strands,
  /// each as wide as those it stands for, drawn again every frame into the set's vertices and a BLAS of
  /// their own built over them (render::liveShare; the head of each part's triangles, so a hit reads the
  /// part's own tables). Not where no set's strands are in the order of their level of detail
  /// (scene::Strands::lodOrdered).
  bool settlesLive() const;
  /// Whether the TLAS stands on the live hair's BLASes now (recordLiveBuild), not the sets' own
  /// (recordSettleBuild): shared with the versions that share the hair; the render thread's
  bool drawnLive() const;
  /// Makes what drawing its live hair takes where it isn't made: the live BLASes, and a settle scratch
  /// large enough for their builds. Before a frame draws the live hair; the render thread's, which counts
  /// them for the build thread (as it does the scratch) and lets them go as the hair is drawn whole again
  /// (recordSettleBuild). Nothing of it is made before, so a hair never drawn moving costs none of it.
  /// @return false where it doesn't fit in GPU memory: none of the live BLASes made then
  bool makeLiveHair();
  /// What the ribbons' pass reads to draw settling set `set`'s live hair: none of its strands where it has
  /// no live BLAS
  shaderio::RibbonPush liveRibbonPush(uint32_t set) const;
  /// Records the live hair's BLASes built anew over the ribbons the frame drew (liveRibbonPush), and the
  /// TLAS over them in the sets' own BLASes' place, until recordSettleBuild puts those back; makeLiveHair
  /// must have made them
  void recordLiveBuild(VkCommandBuffer cmd);
  /// Records the settling strands put back as drawn: their points, still, and their cage. The ribbons
  /// are then drawn again and the BLASes built (recordSettleBuild) by the caller.
  void recordSettleReset(VkCommandBuffer cmd);
  /// Records the settling strands' BLASes built anew over the ribbons as they stand (into ones of their
  /// full size where they were compacted), and the TLAS over them, after the ribbons' writes; the path
  /// tracer may read them after it. Their compacted sizes are asked for after it (compactSettled). The
  /// live BLASes go once the frames before are done with them (takeReplaced).
  void recordSettleBuild(VkCommandBuffer cmd);
  /// The settle ended in a frame the GPU has finished: its BLASes compacted (each copied into one of
  /// its compacted size, the TLAS built again over them) and the settle's scratch let go, made again by a
  /// version that settles anew. Does nothing where that is done, or the settle didn't end.
  /// @return false while the compacted sizes asked for aren't in: to be called again the next frame (a few
  ///         times, then it gives up compacting and lets the scratch go)
  bool compactSettled(VkCommandBuffer cmd);
  /// Whether its hair has settled as far as it settles (shared with the versions that share the hair)
  bool settled() const;
  /// Its settle ended: its hair is settled (`done`), or put back as drawn and about to settle anew
  void setSettled(bool done);
  /// What it replaced on the render thread (its settling BLASes moved into others, compacted; the settle's
  /// scratch let go), which the frames in flight may still read: for the caller to free once they are done
  std::shared_ptr<void> takeReplaced();
  /// Takes `before`'s settle scratch where it shares its settling hair, still settling, and has none of its
  /// own: as it is drawn in `before`'s place (on the render thread, whose queue orders their builds)
  void takeSettleScratch(GpuScene& before);

private:
  struct Pending;  // what plan() works out for create() and build(), until built()
  /// What it replaced on the render thread while frames in flight may still read it (takeReplaced)
  struct Replaced;
  /// What is measured of the images (a normal map's relief, an emissive one's mean), each once while it
  /// lives: shared by the versions made one on another, read and written by their plans alone (the build
  /// thread), so an edit of a scene of hundreds of maps doesn't measure them again
  struct Measures;

  /// Its own buffers (not those it shares), for a pass over them all; but the settle's scratch, which the
  /// render thread makes and lets go (m_settleScratchBytes)
  auto buffers(this auto& self) {
    return std::array{&self.m_parts,         &self.m_materials,   &self.m_instances,
                      &self.m_lights,        &self.m_emitters,    &self.m_instanceEmitters,
                      &self.m_lightProfiles, &self.m_tlasScratch, &self.m_water};
  }
  /// What the props hidden keep once `made` (none: no version) is made on `drawn` and `before`
  static std::shared_ptr<const Hidden> hiddenOf(const scene::RenderScene& scene,
                                                const GpuScene*           drawn,
                                                const Hidden*             before,
                                                const GpuScene*           made);
  /// Its settle's scratch is `scratch` now (none: let go), its bytes said for the build thread to count
  void setSettleScratch(nvvk::Buffer scratch);
  /// Makes its settle's scratch `bytes` big at least where it was let go (once it last settled) or is
  /// smaller (the live hair's builds may take more), the one before replaced; the render thread's
  /// @return false where it doesn't fit in GPU memory: the one it has kept
  bool ensureSettleScratch(VkDeviceSize bytes);
  /// What it replaced on the render thread so far this frame (takeReplaced), made where nothing was yet
  Replaced& replaced();
  /// Builds the new BLASes that never build again through `run` in batches, each compacted before the
  /// next is built; `first` says whether the first commands run are its, and then the uploads' copies
  /// must be waited for first
  [[nodiscard]] std::string buildCompacted(const Run& run, bool& first);
  /// Writes the TLAS's instances, each BLAS where it stands now
  void writeInstances();
  /// Where settling set `set`'s BLAS stands, for a TLAS row: none (the row inactive) until it is built
  VkDeviceAddress settleBlasAddress(uint32_t set) const;

  nvvk::ResourceAllocator*               m_alloc  = nullptr;
  VkDevice                               m_device = VK_NULL_HANDLE;
  nvvk::Buffer                           m_parts, m_materials;
  nvvk::Buffer                           m_instances;  // the TLAS's, mapped: written before each of its builds
  nvvk::Buffer                           m_lights, m_emitters, m_instanceEmitters;
  nvvk::Buffer                           m_lightProfiles;  // the lights' photometric webs (SceneLights::profiles)
  uint32_t                               m_lightCount = 0, m_emitterCount = 0;
  nvvk::Buffer                           m_water;        // the skin's water (packedWater), where the scene has it
  PackedWater                            m_waterLayout;  // where its arrays start in it (its bytes let go once copied)
  std::vector<glm::vec3>                 m_lamps;        // lamps()
  std::shared_ptr<const Textures>        m_textures;
  std::vector<std::shared_ptr<Geometry>> m_geometries;  // its vertex sets, each once
  std::vector<std::shared_ptr<Blas>>     m_blases;      // its BLASes but the settling hair's, each once
  /// Each layout BLAS's physical one: of m_blases, or (past their count) a settling one of m_settle's
  std::vector<uint32_t>                m_blasOf;
  BlasLayout                           m_layout;  // its instances, which TLAS rows the tables follow
  nvvk::AccelerationStructure          m_tlas;
  nvvk::AccelerationStructureBuildData m_tlasBuild{.asType = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR};
  nvvk::Buffer                         m_tlasScratch;    // its TLAS's builds', kept: small
  nvvk::Buffer                         m_settleScratch;  // its settling BLASes' builds', until settled
  /// m_settleScratch's bytes, which the build thread counts (countMemory) while the render thread moves it
  std::atomic<uint64_t>                   m_settleScratchBytes{0};
  bool                                    m_tlasBuilt        = false;
  VkDeviceSize                            m_scratchAlignment = 0;  // what an AS build's scratch must be aligned to
  std::shared_ptr<Settle>                 m_settle;
  std::shared_ptr<Measures>               m_measures;
  std::unique_ptr<Pending>                m_pending;
  std::shared_ptr<Replaced>               m_replaced;
  HitOwners                               m_hitOwners;  // each instance's geometries' owners, for a pick
  std::shared_ptr<const scene::WorldDraw> m_world;      // its scene's planet
  uint64_t m_look = 0;  // what it draws but a planet's ground, hashed (Change::groundStreamed)
  Stats    m_stats;
  Change   m_change;
};

}  // namespace fv::render
