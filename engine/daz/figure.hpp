#pragma once

#include "engine/daz/library.hpp"
#include "engine/scene/model.hpp"

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace fv::daz {

/// How a DAZ asset is loaded
struct LoadOptions {
  /// The widest a texture is drawn, pixels: a larger one keeps its levels from this size down. DAZ's
  /// skins come at 4096; at 2048 a figure's maps take a quarter of the memory, and a figure filling
  /// a 1080p view shows no difference.
  uint32_t maxTextureSize = 2048;
};

/// A DAZ asset as the renderer draws it, and what was left out
struct LoadedAsset {
  scene::Model             model;
  std::vector<std::string> notes;  ///< what of it isn't drawn, or couldn't be read, a line each
};

/// Loads the .duf at library path `asset` (a figure, a character, a prop) and the items worn on it
/// (`worn`: .duf library paths, its eyes, mouth, lashes, brows and clothes, each read once however
/// often it is listed), as they stand at rest: each
/// node's geometry with its UV set, as triangles in metres (DSON's are centimetres), a part for each
/// of its material groups with the material the file gives that group, and the images they read,
/// decoded beside each other. Not yet: posing, morphs, subdivision, material presets, and props'
/// nodes' own transforms.
/// @return the model, or why the asset couldn't be loaded; a worn item that can't be is a note
[[nodiscard]] std::expected<LoadedAsset, std::string> loadAsset(AssetStore&                  store,
                                                                const std::string&           asset,
                                                                std::span<const std::string> worn,
                                                                const LoadOptions&           options = {});

}  // namespace fv::daz
