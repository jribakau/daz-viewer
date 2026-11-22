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
/// Parts placed once at the same transform share one BLAS, each as one of its geometries: one TLAS
/// instance for all of them. A ray then searches one tree, where with a BLAS a part it searched every
/// part whose box it crossed, and the parts of a set or a figure overlap through each other. A part
/// placed more than once keeps a BLAS of its own, which each placement instances.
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
    uint32_t  blas      = 0;
    glm::mat4 toWorld   = glm::mat4(1.0f);
    uint32_t  placement = 0;  ///< a part's own BLAS's instance: the placement it draws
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
/// place among its model's parts (whose material is the surface hit); and the placement itself
struct HitOwner {
  uint32_t prop      = 0;
  uint32_t node      = 0;
  uint32_t part      = 0;
  uint32_t placement = 0;  ///< of the scene's (scene::RenderScene::placements)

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

/// Each instance's geometries' owners, as `layout` lays `scene` out
HitOwners hitOwners(const BlasLayout& layout, const scene::RenderScene& scene);

/// The prop each entry of the part table is of (scene::Placement::prop), in the layout's entry order:
/// what the selection's outline reads of a hit on the GPU. A part is a prop's alone: every placement
/// of it is that prop's.
std::vector<uint32_t> entryProps(const BlasLayout& layout, const scene::RenderScene& scene);

}  // namespace fv::render
