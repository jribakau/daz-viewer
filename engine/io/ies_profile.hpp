#pragma once

#include "engine/scene/scene.hpp"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <span>
#include <string>

namespace fv::io {

/// The most vertical or horizontal angles a photometric web may have: far past any real file's (a
/// 1-degree grid is 181 by 361), and what keeps a bad file's candela table under 4 MB
constexpr int kMaxIesAngles = 1024;

/// Reads an IESNA LM-63 photometric web (an .ies file: EXT_lights_ies's, a DAZ light's Light Profile)
/// as the old renderer did (its ies_profile.cpp): each horizontal plane's candela resampled a degree
/// at a time from the axis (the web's nadir, 0) to straight back (180), the planes averaged into one
/// curve, its peak scaled to 1; TILT data is read past, not applied. Past the vertical angles the file
/// gives (a downlight's 0 to 90), the light is none, where the old renderer carried the last angle's on.
/// `name` names it, and its bytes are kept with it (LightProfile::file).
/// @return the profile, or why the file isn't one
[[nodiscard]] std::expected<scene::LightProfile, std::string> parseIesProfile(std::span<const std::byte> bytes, std::string name);
/// Reads the .ies file at `path` (parseIesProfile), named by its file name
[[nodiscard]] std::expected<scene::LightProfile, std::string> readIesProfile(const std::filesystem::path& path);

}  // namespace fv::io
