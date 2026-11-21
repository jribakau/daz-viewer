#pragma once

#include "engine/daz/formula.hpp"
#include "engine/daz/library.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fv::daz {

/// A dial a figure's Morphs folder holds (a modifier with a value): a shape, its deltas moving the
/// figure's vertices, or a controller whose formulas drive other dials and the joints
struct MorphDial {
  std::string                            id;    ///< its modifier's ("RKS_Leyla_Head-0xa749f78"), as formulas name it
  std::string                            name;  ///< its modifier's name, as a scene file names it
  std::string                            file;  ///< its .dsf's library path
  float                                  value = 0.0f;     ///< its own, until something sets it
  std::optional<std::pair<float, float>> limits;           ///< what its value is clamped to; none when it isn't
  uint32_t                               vertexCount = 0;  ///< the mesh its deltas are for; 0 for a controller
  std::string                            hdFile;  ///< the library path of its HD detail (a .dhdm), when it has one
};

/// What a figure's Morphs folders hold, read once: each dial, and the formulas their files bring
/// (but those that move joints' end points, which nothing reads), without their deltas
struct MorphIndex {
  std::vector<MorphDial>                    dials;
  std::vector<Formula>                      formulas;
  std::unordered_map<std::string, uint32_t> byId;    ///< a dial by its id
  std::unordered_map<std::string, uint32_t> byName;  ///< by its name, then its file's stem, lower case
  size_t                                    files  = 0;
  size_t                                    unread = 0;  ///< files and formulas that couldn't be read

  /// A dial by its id, else its name or its file's stem (whatever their case)
  const MorphDial* find(std::string_view key) const;
};

/// The index of every .dsf below `folder` (a library path: "data/Daz 3D/Genesis 9/Base/Morphs") in the
/// library's folders, the first folder's file where two have the same; its files read beside each
/// other, and the index kept by `store` for the next figure that asks
std::shared_ptr<const MorphIndex> indexMorphs(AssetStore& store, const std::string& folder);

/// A dial's deltas, read from its file: each [vertex, dx, dy, dz], centimetres
std::expected<std::vector<std::pair<uint32_t, glm::vec3>>, std::string> readDeltas(AssetStore& store, const MorphDial& dial);

}  // namespace fv::daz
