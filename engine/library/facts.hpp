#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fv::library {

/// A file a product installs, as its manifest describes it
struct ManifestAsset {
  std::string path;         ///< its library path, forward slashes, without a leading one; UTF-8
  std::string contentType;  ///< what DAZ's content database calls it ("Follower/Wardrobe/Shirt", "Preset/Pose"); empty
  std::vector<std::string> categories;       ///< where DAZ Studio files it ("/Default/Wardrobe/Outerwear/Tops")
  std::vector<std::string> compatibilities;  ///< what it is for: a figure ("/Genesis 9/Base"), an item a material recolours

  bool operator==(const ManifestAsset&) const = default;
};

/// A product as DAZ's install metadata (a Runtime/Support/*.dsx manifest) describes it
struct ManifestProduct {
  std::string                name;
  std::string                token;   ///< the store's id for it ("100017"), its ProductToken; empty
  std::string                store;   ///< whose store sells it ("DAZ 3D"); empty
  std::string                artist;  ///< the first artist it names; empty
  std::vector<ManifestAsset> assets;

  bool operator==(const ManifestProduct&) const = default;
};

/// The products a ContentDBInstall manifest (a .dsx, XML) describes, and their files; of a damaged one,
/// what comes before the damage
std::vector<ManifestProduct> parseManifest(std::string_view xml);

/// The `type` of a DSON file's `asset_info` ("wearable", "preset_pose"), read from (the start of) its
/// text: the object's own member, not one nested in it. Empty when it has none, or the text is cut
/// before it.
std::string declaredType(std::string_view text);

/// Whether a DAZ script's text starts as DAZ Studio's preset saver starts a script material preset
/// ("// DAZ Studio version 4.x filetype Materials Preset"): the one kind of .dsa the library lists,
/// read as data
bool isScriptMaterialPreset(std::string_view text);

/// The DSON type a script material preset is taken for: a .duf material preset's
constexpr std::string_view kPresetMaterial = "preset_material";

/// How much of a DSON file's text a head read takes: `asset_info` comes first in every file DAZ
/// Studio writes, well inside it (the old app's metadata.rs read as much)
constexpr size_t kHeadBytes = 16 * 1024;

/// The first `most` bytes of a file's text, inflated when it is gzipped (as DAZ Studio saves most
/// .duf files): only as much of it is read and inflated as that takes
/// @return the text, shorter for a shorter file; none when the file can't be read
std::optional<std::string> readHead(const std::filesystem::path& file, size_t most = kHeadBytes);

}  // namespace fv::library
