#pragma once

#include <expected>
#include <filesystem>
#include <span>
#include <string>

namespace fv::app {

/// Where an image a user picks for a surface's map is kept when it isn't in the content library (the old
/// app's images.rs USER_DIR): under the first content folder, by its content's hash
inline constexpr char kUserTextures[] = "Runtime/Textures/FigureViewer/User";

/// The image files a map can be swapped for, by extension (the old app's TEXTURE_EXTENSIONS)
inline constexpr const char* kImageExtensions[] = {"png", "jpg", "jpeg", "tif", "tiff", "bmp", "tga", "webp"};

/// The library path a scene file names the image at `file` by, for a surface's map ("/Runtime/Textures/..."):
/// where it is in one of the content folders `roots`, or else a copy of it made once in the first,
/// under kUserTextures/<its bytes' FNV-1a 64 hash>/<its name, every character outside A-Z a-z 0-9 . _ -
/// made _>, as the old app copied one (so its scene files name the same)
/// @return the path, or why it can't be one
std::expected<std::string, std::string> libraryImage(const std::filesystem::path& file, std::span<const std::filesystem::path> roots);

}  // namespace fv::app
