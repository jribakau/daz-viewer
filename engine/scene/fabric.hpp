#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace fv::scene {

/// A built-in fabric a garment's surface can wear as a fine tiled detail (the `fabric` edit), as the
/// Wardrobe tab offers it: what it is called and what it is for, and its weave's real size, relief and
/// roughness (the old renderer's figure/materials/fabric.cpp, from everyday cloth's thread counts)
struct FabricInfo {
  std::string_view key;     ///< as the `fabric` edit names it
  std::string_view label;   ///< as the tab shows it
  std::string_view title;   ///< what it is for, a tooltip
  float tileMetres = 0.0f;  ///< one tile of its maps on the cloth, metres: the threads drawn on it at its count
  float relief     = 0.0f;  ///< the yarns' rise over a tile, as a share of the tile
  float roughness  = 1.0f;  ///< what it does to the surface's roughness, a factor
};
/// The built-in fabrics, in the order the tab lists them (scene::fabrics()' order)
std::span<const FabricInfo> fabricInfos();
/// The fabric of that key; none for one there isn't
const FabricInfo* findFabric(std::string_view key);

/// A fabric's tile: its height and roughness maps, 8-bit grey, a side of kFabricSize, seamless as they
/// repeat; and its preview, its relief lit from the upper left, 8-bit grey (sRGB), a side of
/// kFabricPreviewSize
struct FabricTile {
  std::vector<uint8_t> height;  ///< its full range used
  std::vector<uint8_t> rough;   ///< a multiplier, about 0.5 (128) on average
  std::vector<uint8_t> preview;
};
/// The side of a fabric's maps, pixels (the old app's fabrics.rs SIZE): a tile holds several repeats
/// of its weave, so its levels stay clean
constexpr uint32_t kFabricSize = 512;
/// The side of its preview, pixels: half its maps'
constexpr uint32_t kFabricPreviewSize = kFabricSize / 2;

/// Makes the tile of fabric `key` (the old app's fabrics.rs, the same pixels): each pattern a function
/// periodic on the tile (a weave of two yarns, a knit's loops, corduroy's wales, leather's grain), 2 x 2
/// samples a pixel, the height normalised to its full range, the roughness's mean moved to the middle.
/// Its rows are made beside each other. Deterministic.
/// @return its tile; none for a key that isn't a fabric's
std::optional<FabricTile> makeFabric(std::string_view key);

}  // namespace fv::scene
