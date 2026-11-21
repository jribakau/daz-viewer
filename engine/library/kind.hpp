#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace fv::library {

/// What a library file is, as the Library sorts it: the order its kinds are listed in
enum class Kind : uint8_t {
  Figure,    ///< a character or a figure (people, creatures)
  Wardrobe,  ///< what a figure wears: clothes, shoes, jewellery, and its brows and lashes
  Hair,
  Pose,      ///< a pose, an expression, an animation
  Shape,     ///< a morph preset: a body's or a face's shape dialled in
  Material,  ///< a material or shader preset, a layered image
  Prop,
  Set,      ///< an environment, a scene, a scene subset
  Light,    ///< a light preset
  Camera,   ///< a camera preset
  Render,   ///< render settings
  Utility,  ///< scripts, readmes, support files, property and simulation presets, morph removers
  Other,
};
/// How many kinds there are
constexpr size_t kKindCount = size_t(Kind::Other) + 1;

/// A set of kinds, a bit each
using KindSet = uint32_t;
constexpr KindSet kindBit(Kind kind) {
  return KindSet(1) << unsigned(kind);
}
/// Every kind
constexpr KindSet kAllKinds = (KindSet(1) << kKindCount) - 1;

/// What the Library calls a kind ("Characters", "Wardrobe"), in English
std::string_view kindLabel(Kind kind);

/// Whether a file of `kind` is added to the scene as a prop of its own (a figure, a prop, a set, a light
/// preset); the others go on one (what a figure wears, a pose, a material)
bool addsToScene(Kind kind);

/// What is known of a library file to tell its kind by
struct KindFacts {
  std::string_view             path;          ///< its library path
  std::string_view             contentType;   ///< its product's content type for it (ManifestAsset); empty
  std::span<const std::string> categories;    ///< its product's categories for it
  std::string_view             declaredType;  ///< the type the file declares (declaredType()); empty
};

/// A library file's kind: by its product's content type (and categories), else by the type it
/// declares, else by its folders and name; a readme's or documentation's name says Utility first
Kind classify(const KindFacts& facts);

/// Whether a folder's name (lowercase) is one products keep material presets in: "Materials",
/// "Iray Materials", "Colors", "Shader Presets" and the like
bool isMaterialFolder(std::string_view folder);

}  // namespace fv::library
