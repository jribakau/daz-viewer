#pragma once

#include <filesystem>
#include <vector>

namespace fv::app {

/// The folder at `relative` below `from` or the nearest folder above it that has one, as the
/// repository's are from a build in it (build/bin/Release); empty when none has
std::filesystem::path findFolderAbove(const std::filesystem::path& from, const std::filesystem::path& relative);

/// The DAZ content library's folders: the settings' (QSettings "daz/libraries"), or else the
/// repository's assets/daz above the app's folder; none when there are neither
std::vector<std::filesystem::path> contentLibrary();

}  // namespace fv::app
