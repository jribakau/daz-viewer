#pragma once

#include "engine/plants/kit.hpp"
#include "engine/plants/land.hpp"
#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace fv::plants {

/// The kit's plants as the scene draws them (the old renderer's held variants and tile patches): every
/// model held, its materials, images, vertex sets and parts in one table each, each role's variants (in
/// the kit's order) by their parts there, and the tiles of grass and its drifts as meshes of their own. Made
/// once for a kit and what it plants (the tiles by the covers' density), shared by every draw: the GPU keeps
/// what a draw shares with the last by these objects.
struct Garden {
  /// A variant of a role, drawn at a place by its parts each at `place * base`
  struct Variant {
    std::vector<uint32_t> parts;  ///< of the garden's
    glm::mat4             base{1.0F};
    float                 halfWidth = 0.0F;
    float                 height    = 0.0F;
  };
  /// A tile's mesh: its cover's plants merged into one vertex set, a part a material
  struct Tile {
    Cover                 cover;
    std::vector<uint32_t> parts;  ///< of the garden's; none where the kit has none of its role
    uint64_t              plants = 0;
  };

  std::vector<scene::Material>                        materials;
  std::vector<std::shared_ptr<const scene::Image>>    images;
  std::vector<std::shared_ptr<const scene::Vertices>> sets;
  std::vector<scene::Part>                            parts;  ///< `vertices` of `sets`, `material` of `materials`
  std::map<std::string, std::vector<Variant>>         roles;
  std::vector<Tile>                                   tiles;  ///< as added (addTile)

  /// A role's variants: its own, or the role it is drawn as where the kit has none of its own (`drawnAs`);
  /// null for none
  const std::vector<Variant>* variantsOf(const std::string& role, const std::string& drawnAs = {}) const;
  /// The vertex sets' and triangles' bytes, about as uploaded, and the images'
  uint64_t meshBytes() const;
  uint64_t imageBytes() const;
};

/// A garden of `models` (each a kit plant read, readPlant): their tables, and each role's variants
Garden gardenOf(std::span<const std::shared_ptr<const PlantModel>> models);

/// Adds the tile of `cover` to `garden` (the old renderer's makeBackdropPatch): its plants (`patch`, of
/// `seed`) merged into one mesh of the role's variants, each where the tile has it, a part a material. What
/// every variant's sets have the mesh has: colours when any does (white for the rest), tangents and texture
/// coordinates only when all do. A tinted cover draws with copies of its plants' materials, tinted (a
/// vertex colour would tint only the light a leaf reflects, not what it passes on).
/// @return its index in Garden::tiles
size_t addTile(Garden& garden, const Cover& cover, int seed);

}  // namespace fv::plants
