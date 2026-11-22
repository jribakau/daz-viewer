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

/// The DAZ content library's folders in search order: the repository's (repositoryLibrary) first, as the
/// old app searched its installed products before the user's library, then the settings' (QSettings
/// "daz/libraries", File › Preferences); none when there are neither
std::vector<std::filesystem::path> contentLibrary();
/// The repository's assets/daz above the app's folder, where the old app installed products: always
/// searched, first; empty when there is none
std::filesystem::path repositoryLibrary();
/// The folders searched: `repository` first unless it is empty, then `saved` in their order, each folder
/// once (sameFolder)
std::vector<std::filesystem::path> searchOrder(const std::filesystem::path&              repository,
                                               const std::vector<std::filesystem::path>& saved);
/// Whether `a` and `b` are the same folder: the same on disk (a junction to it too), else by name as
/// Windows reads one (either case, either separator)
bool sameFolder(const std::filesystem::path& a, const std::filesystem::path& b);
/// The content library's folders as the settings keep them, in search order, after the repository's
std::vector<std::filesystem::path> savedContentLibrary();
/// Keeps `folders` as the content library's, in search order after the repository's
void setContentLibrary(const std::vector<std::filesystem::path>& folders);

/// Where what is made of the content library's files is kept between runs: the folder the settings
/// keep ("daz/cache", File › Preferences), else defaultContentCache()
std::filesystem::path contentCache();
/// The user's cache folder's "daz" (%LOCALAPPDATA%/Figure Viewer/Figure Viewer/cache/daz)
std::filesystem::path defaultContentCache();
/// Keeps `folder` as the cache's; empty: the default again
void setContentCache(const std::filesystem::path& folder);

}  // namespace fv::app
