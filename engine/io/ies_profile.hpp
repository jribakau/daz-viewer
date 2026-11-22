#pragma once

#include "engine/scene/scene.hpp"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace fv::io {

/// The most vertical or horizontal angles a photometric web may have: far past any real file's (a
/// 1-degree grid is 181 by 361), and what keeps a bad file's candela table under 4 MB
constexpr int kMaxIesAngles = 1024;

/// parseIesProfile's reason for a web read whole that gives no light anywhere (its candela all 0): a
/// lamp of it is dark, where one of a file that can't be read shines evenly
inline constexpr std::string_view kIesGivesNoLight = "it gives no light";

/// Reads an IESNA LM-63 photometric web (an .ies file: EXT_lights_ies's, a DAZ light's Light Profile)
/// as the old renderer did (its ies_profile.cpp): each horizontal plane's candela resampled a degree
/// at a time from the axis (the web's nadir, 0) to straight back (180), the planes averaged into one
/// curve, its peak scaled to 1; TILT data is read past, not applied. Angles out of order are put in
/// order first. Past the vertical angles the file gives (a downlight's 0 to 90), the light is none,
/// where the old renderer carried the last angle's on (LM-63: a web gives no light past its angles).
/// `name` names it, and its bytes are kept with it (LightProfile::file).
/// @return the profile, or why the file isn't one (kIesGivesNoLight for a dark one)
[[nodiscard]] std::expected<scene::LightProfile, std::string> parseIesProfile(std::span<const std::byte> bytes, std::string name);
/// Reads the .ies file at `path` (parseIesProfile), named by its file name
[[nodiscard]] std::expected<scene::LightProfile, std::string> readIesProfile(const std::filesystem::path& path);

}  // namespace fv::io
