#pragma once

#include <filesystem>
#include <vector>

namespace fv::app {

/// The folder at `relative` below `from` or the nearest folder above it that has one, as the
/// repository's are from a build in it (build/bin/Release); empty when none has
std::filesystem::path findFolderAbove(const std::filesystem::path& from, const std::filesystem::path& relative);

/// The content library's folder a file dialog for a figure's poses and animations opens in, as the old
/// app's did
inline constexpr char kPeopleFolder[] = "People";

/// The DAZ content library's folders: the settings' (QSettings "daz/libraries"), or else the
/// repository's assets/daz above the app's folder; none when there are neither
std::vector<std::filesystem::path> contentLibrary();

/// Where what is made of the content library's files is kept between runs: the user's cache
/// folder's "daz" (%LOCALAPPDATA%/Figure Viewer/Figure Viewer/cache/daz)
std::filesystem::path contentCache();

}  // namespace fv::app
