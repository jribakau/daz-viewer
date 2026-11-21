#pragma once

#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace fv::app {

/// Where an image a user picks for a surface's map is kept when it isn't in the content library (the old
/// app's images.rs USER_DIR): under the first content folder, by its content's hash
inline constexpr char kUserTextures[] = "Runtime/Textures/FigureViewer/User";

/// The image files a map can be swapped for, by extension: those the engine decodes (io::decodeImage), the
/// old app's EXTENSIONS but BMP, TGA and WebP, which it can't
inline constexpr const char* kImageExtensions[] = {"png", "jpg", "jpeg", "tif", "tiff"};

/// A file's name with every character outside A-Z a-z 0-9 . _ - made one _ (UTF-8 read a character at a
/// time, as the old app's sanitise: "a b/ç?.PNG" is "a_b___.PNG")
std::string sanitisedName(std::string_view name);

/// A library path as the old app wrote one into a scene file, as DSON writes paths: a ' ', '%', '|', '#',
/// '?' or a control character percent-encoded, which the engine's decodeUri reads back
std::string encodedRel(std::string_view rel);

/// The library path a scene file names the image at `file` by, for a surface's map ("/Runtime/Textures/...",
/// encodedRel): where it is in one of the content folders `roots`, when the library finds it there (no
/// earlier folder has a file of that path); else a copy of it made once in the first, under
/// kUserTextures/<its bytes' FNV-1a 64 hash>/<sanitisedName>, as the old app copied one (so its scene files
/// name the same). Refused: an extension not in kImageExtensions, or a file that doesn't begin as an image
/// the engine decodes. It reads the whole file and may write a copy: call it off the UI thread.
/// @return the path, or why it can't be one
std::expected<std::string, std::string> libraryImage(const std::filesystem::path& file, std::span<const std::filesystem::path> roots);

}  // namespace fv::app
