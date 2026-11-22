#include "app/folders.hpp"

#include <QCoreApplication>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>

namespace fv::app {

namespace {
// the settings' list of content folders, and the repository's own library
constexpr char kLibrariesKey[]  = "daz/libraries";
constexpr char kCacheKey[]      = "daz/cache";
constexpr char kAssetsLibrary[] = "assets/daz";
constexpr char kContentCache[]  = "daz";
}  // namespace

std::filesystem::path findFolderAbove(const std::filesystem::path& from, const std::filesystem::path& relative) {
  std::error_code unreadable;  // a folder that can't be looked in is passed over
  for(std::filesystem::path folder = from; !folder.empty(); folder = folder.parent_path()) {
    if(const std::filesystem::path found = folder / relative; std::filesystem::is_directory(found, unreadable))
      return found;
    if(folder == folder.parent_path())
      break;  // the drive's root
  }
  return {};
}

std::vector<std::filesystem::path> savedContentLibrary() {
  std::vector<std::filesystem::path> folders;
  for(const QString& folder : QSettings().value(kLibrariesKey).toStringList())
    folders.emplace_back(folder.toStdWString());
  return folders;
}

void setContentLibrary(const std::vector<std::filesystem::path>& folders) {
  QStringList saved;
  for(const std::filesystem::path& folder : folders)
    saved << QString::fromStdWString(folder.wstring());
  QSettings settings;
  if(saved.isEmpty())
    settings.remove(kLibrariesKey);
  else
    settings.setValue(kLibrariesKey, saved);
}

std::vector<std::filesystem::path> contentLibrary() {
  std::vector<std::filesystem::path> folders = savedContentLibrary();
  if(folders.empty())
    if(std::filesystem::path assets = findFolderAbove(QCoreApplication::applicationDirPath().toStdWString(), kAssetsLibrary);
       !assets.empty())
      folders.push_back(std::move(assets));
  return folders;
}

std::filesystem::path defaultContentCache() {
  const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
  return cache.isEmpty() ? std::filesystem::path() : std::filesystem::path(cache.toStdWString()) / kContentCache;
}

std::filesystem::path contentCache() {
  const QString chosen = QSettings().value(kCacheKey).toString();
  return chosen.isEmpty() ? defaultContentCache() : std::filesystem::path(chosen.toStdWString());
}

void setContentCache(const std::filesystem::path& folder) {
  QSettings settings;
  if(folder.empty() || folder == defaultContentCache())
    settings.remove(kCacheKey);
  else
    settings.setValue(kCacheKey, QString::fromStdWString(folder.wstring()));
}

}  // namespace fv::app
