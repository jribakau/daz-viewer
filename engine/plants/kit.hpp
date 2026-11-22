#pragma once

//-------------------------------------------------------------------------------------------------------
// The backdrop's kit: the folder of plant models and ground maps the land and a planet are planted with
// (the old renderer's fv_host_backdrop.cpp readBackdropKit; the old app's backdrop_kit.rs writes it, as
// kit_fetch.hpp does here). Its kit.json says what each file is:
//
//   {"version": 1, "recipe": n,
//    "plants": [{"role": "grass" | "flower" | "fern" | "sapling" | "tree" | "grown" | "shrub" | "rock" | ...
//                "file": "<glTF, relative>", "heaviest"?: <triangles: a variant with more is left out>}, ...],
//    "ground": {"<kind>": {"diffuse"?, "normal"?, "arm"?: "<image, relative>", "tile"?: <metres>,
//                          "color"?, "tint"?, "tintDry"?, "tintWoods"?, "albedo"?, "mean"?: [r, g, b] linear}}}
//
// Beside it a kit.local.json may list plants of the user's own the same way ({"plants": [...]}): models
// made on this machine that may not be passed on with the app. A download neither writes it nor removes
// what it lists, and its plants stand beside the kit's of their roles.
//
// Every node of a plant's file that draws is a variant of it (a tree's file holds several trees): drawn at
// its places with its own turn and scale, its place in its file dropped.
//-------------------------------------------------------------------------------------------------------

#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace fv::plants {

/// What the kit holds: raised when the old app's lists change, so an older kit is fetched again (what it
/// already has is kept: only the files that are new are fetched). The old app's RECIPE, which a kit of its
/// writes as this one does.
inline constexpr uint64_t kKitRecipe = 11;
/// kit.json's own version
inline constexpr uint64_t kKitVersion = 1;
/// The list's file, and the user's own beside it
inline constexpr char kKitFile[]      = "kit.json";
inline constexpr char kKitLocalFile[] = "kit.local.json";
/// Mature woods' role: the grown firs, fetched only for them
inline constexpr char kGrownRole[] = "grown";

/// A plant the kit lists
struct KitPlant {
  std::string           role;
  std::filesystem::path file;                                   ///< absolute
  uint64_t              heaviest                          = 0;  ///< a variant of more triangles is left out; 0 none is
  bool                  operator==(const KitPlant&) const = default;
};

/// A ground's maps (a backdrop's kind, or one of a planet's layers: world::kGroundKinds)
struct KitGround {
  std::filesystem::path diffuse, normal, arm;  ///< absolute, empty for none
  float                 tile = 2.0F;           ///< metres a repeat of its maps covers
  /// Linear colours, x < 0 for none: its colour without a diffuse map; what the colour is multiplied by,
  /// and that in the ground's drier drifts (`tint`'s when not given) and where the far ground is a wood;
  /// what the land reflects seen from afar; what the diffuse map reflects on average (a planet's ground
  /// takes the map over it: its grain, not its colour)
  glm::vec3 color{-1.0F};
  glm::vec3 tint{1.0F};
  glm::vec3 tintDry{1.0F};
  glm::vec3 tintWoods{-1.0F};
  glm::vec3 albedo{-1.0F};
  glm::vec3 mean{-1.0F};
  bool      operator==(const KitGround&) const = default;
};

/// What a kit folder lists
struct KitList {
  std::filesystem::path            dir;
  uint64_t                         recipe = 0;
  std::vector<KitPlant>            plants;  ///< kit.json's, then kit.local.json's
  std::map<std::string, KitGround> ground;
  /// The models a role is drawn with, in the list's order
  std::vector<const KitPlant*> of(const std::string& role) const;
};

/// Why a folder has no kit: none was fetched there (no kit.json), or what is wrong with it
struct KitError {
  bool        missing = false;
  std::string what;
};
/// The kit `dir` holds (kit.json, and kit.local.json beside it)
std::expected<KitList, KitError> readKitList(const std::filesystem::path& dir);

/// Whether a folder holds this build's kit (the old app's status): ready, of another recipe (a fetch only
/// brings it up to date), and with Mature woods' grown firs
struct KitStatus {
  bool ready                              = false;
  bool stale                              = false;
  bool mature                             = false;
  bool operator==(const KitStatus&) const = default;
};
KitStatus kitStatus(const std::filesystem::path& dir);

/// A plant's model as the scene draws it: its file read and flattened at rest, each of its nodes that draw
/// a variant
struct PlantModel {
  /// A node that draws: its parts, its own turn and scale (its place in the file dropped), and how far it
  /// reaches from its foot on the plan and how high, as that turn and scale have it
  struct Variant {
    std::vector<uint32_t> parts;  ///< of `parts`
    glm::mat4             base{1.0F};
    float                 halfWidth = 0.0F;
    float                 height    = 0.0F;
    uint64_t              triangles = 0;
  };
  std::string                                         role;
  std::filesystem::path                               file;
  std::vector<scene::Material>                        materials;
  std::vector<std::shared_ptr<const scene::Image>>    images;  ///< what the materials read
  std::vector<std::shared_ptr<const scene::Vertices>> sets;
  std::vector<scene::Part>                            parts;  ///< `vertices` of `sets`, `material` of `materials`
  std::vector<Variant>                                variants;
  /// Its vertex sets', triangles' and images' bytes, about as uploaded
  uint64_t bytes() const;
};
/// Reads a kit's plant (io::importGltf), its variants of more than `KitPlant::heaviest` triangles left out
std::expected<PlantModel, std::string> readPlant(const KitPlant& plant, std::stop_token stop = {});

/// A ground's images as the scene draws them, and a material of them (a vertex colour multiplies it): none
/// of an image that isn't there
struct GroundMaps {
  std::shared_ptr<const scene::Image> diffuse, normal, arm;
  scene::Material                     material;  ///< its textures read the images as 0 diffuse, 1 normal, 2 arm
  std::vector<std::shared_ptr<const scene::Image>> images() const;
};
/// The kit's ground `kind`'s maps, decoded; an image that can't be read is said in `notes`
GroundMaps readGround(const KitGround& ground, const std::string& kind, std::vector<std::string>& notes);

}  // namespace fv::plants
