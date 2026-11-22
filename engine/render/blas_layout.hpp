#pragma once

#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <vector>

namespace fv::render {

/// How a scene's parts go into bottom-level acceleration structures, and its placements into the
/// top-level one. Vulkan-free, so a test can check it.
///
/// Parts of one prop placed once at the same transform share one BLAS, each as one of its geometries: one
/// TLAS instance for all of them. A ray then searches one tree, where with a BLAS a part it searched every
/// part whose box it crossed, and the parts of a set overlap through each other. Each prop has BLASes of its
/// own, so one moved, added or taken away leaves the others' as they are (GpuScene shares them with the
/// scene before). A vertex set posed by a skin (Vertices::posed: a figure's body, a garment, its hair) has
/// a BLAS of its own too, so a pose or a reshape that moves it builds or refits that alone. A part placed
/// more than once keeps a BLAS of its own, which each placement instances.
///
/// The part table is laid out BLAS by BLAS: a hit's entry in it is its instance's custom index plus
/// the hit's geometry index.
///
/// A settling strand set's parts (RenderScene::settling) have a BLAS of their own, which is built
/// again once they have settled, and which the strands' collisions don't see (shaders/strand_settle.h's
/// masks).
struct BlasLayout {
  struct Blas {
    std::vector<uint32_t> parts;  ///< scene parts, one geometry each, in this order
    /// Parts placed once: each one's placement (of the scene's), in the same order. Empty for a part's
    /// own BLAS, whose instances each draw a placement of their own (Instance::placement).
    std::vector<uint32_t> placements;
    uint32_t              firstEntry = 0;      ///< where its parts start in `entries`
    bool                  settles    = false;  ///< its parts are a settling strand set's
  };
  struct Instance {
    uint32_t  blas       = 0;
    glm::mat4 toWorld    = glm::mat4(1.0f);
    uint32_t  placement  = 0;      ///< a part's own BLAS's instance: the placement it draws
    bool      shadowless = false;  ///< what it draws may cast no shadow (scene::Placement::shadowless)
  };

  std::vector<Blas>     blases;
  std::vector<Instance> instances;
  std::vector<uint32_t> entries;  ///< the part table's order: every BLAS's parts, one after the other

  /// The scene's placement that `instance`'s geometry `geometry` draws: what a ray that hit it met
  uint32_t placementOf(uint32_t instance, uint32_t geometry) const {
    const Instance& placed = instances[instance];
    const Blas&     blas   = blases[placed.blas];
    return blas.placements.empty() ? placed.placement : blas.placements[geometry];
  }
};

BlasLayout layOutBlases(const scene::RenderScene& scene);

/// What placed the part a ray hit (scene::Placement's): the prop, the node of its model, and the part's
/// place among its model's parts (whose material is the surface hit)
struct HitOwner {
  uint32_t prop = 0;
  uint32_t node = 0;
  uint32_t part = 0;

  bool operator==(const HitOwner&) const = default;
};

/// Who placed what each TLAS instance's geometries draw, on the CPU, for a pick to say what it hit
/// once the GPU reports the instance and the geometry: every placement once
struct HitOwners {
  std::vector<uint32_t> first;   ///< each instance's first geometry's in `owners`
  std::vector<HitOwner> owners;  ///< instance i's geometry g's at first[i] + g

  /// What placed `instance`'s geometry `geometry`; none past the scene's
  std::optional<HitOwner> at(uint32_t instance, uint32_t geometry) const {
    if(instance >= first.size())
      return std::nullopt;
    const uint32_t end = instance + 1 < first.size() ? first[instance + 1] : uint32_t(owners.size());
    return first[instance] + geometry < end ? std::optional(owners[first[instance] + geometry]) : std::nullopt;
  }
};

/// A refit leaves a BLAS's tree as it was built, however far its vertices move: once they are on average
/// more than this share of its size from where they were built (what they all did together taken out), it
/// is built again instead (the old renderer's reshapedFar: Toyen's dForce hair falling, refitted, took a
/// still from 2.4 s to 27 s)
inline constexpr float kRefitFarShare = 0.02f;

/// Whether `now` has moved so far from `built` (samples of a BLAS's vertices as it was built and as they
/// stand, one for one) that a refit would leave its tree not worth tracing (kRefitFarShare); samples of
/// another count can't say, and say not
bool movedFar(const std::vector<glm::vec3>& built, const std::vector<glm::vec3>& now);

/// How a version makes a BLAS it doesn't share with the version drawn
enum class BlasMake : uint8_t {
  Compacted,   ///< built and compacted, never to be refitted: what no edit has moved
  Refittable,  ///< built to be refitted, as built: an edit moved it (a drag's first step), or its tree went far
  Refit,       ///< refitted from the version drawn's, which was built to be
  Polished,    ///< built again to be refitted and compacted: a polish of one an edit moved, once the edits stop
};
/// What the version drawn has of a BLAS: one of the same prop and topology (GpuScene's)
struct BlasBefore {
  bool refittable = false;  ///< built to be refitted, compacted or not
  bool movedFar   = false;  ///< its vertices have gone far from where it was built (movedFar)
};
/// How a version makes a BLAS: a polish's are Polished; else one the version drawn has refittable and not gone
/// far is refitted, one it has otherwise built to be (a drag's first step, or one polished since: a later
/// drag's first step refits that), and one it hasn't built compacted
BlasMake blasMakeOf(bool polish, std::optional<BlasBefore> before);

/// Each instance's geometries' owners, as `layout` lays `scene` out
HitOwners hitOwners(const BlasLayout& layout, const scene::RenderScene& scene);

/// The prop each entry of the part table is of (scene::Placement::prop), in the layout's entry order:
/// what the selection's outline reads of a hit on the GPU. A part is a prop's alone: every placement
/// of it is that prop's.
std::vector<uint32_t> entryProps(const BlasLayout& layout, const scene::RenderScene& scene);
/// The node of its model each entry of the part table was first placed by (scene::Placement::node), in the
/// layout's entry order: Display › Object's colour, with its prop's
std::vector<uint32_t> entryNodes(const BlasLayout& layout, const scene::RenderScene& scene);

}  // namespace fv::render
