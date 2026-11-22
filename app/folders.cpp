#include "app/folders.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>

#include <algorithm>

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

bool sameFolder(const std::filesystem::path& a, const std::filesystem::path& b) {
  std::error_code unreadable;  // one that isn't there: by its name alone
  if(std::filesystem::equivalent(a, b, unreadable))
    return true;
  // as Windows compares names: either case, either separator, a trailing one or not
  return QDir::cleanPath(QString::fromStdWString(a.wstring())).compare(QDir::cleanPath(QString::fromStdWString(b.wstring())), Qt::CaseInsensitive)
         == 0;
}

std::vector<std::filesystem::path> searchOrder(const std::filesystem::path&              repository,
                                               const std::vector<std::filesystem::path>& saved) {
  std::vector<std::filesystem::path> folders;
  if(!repository.empty())
    folders.push_back(repository);
  for(const std::filesystem::path& folder : saved)
    if(std::ranges::none_of(folders, [&](const std::filesystem::path& before) { return sameFolder(before, folder); }))
      folders.push_back(folder);
  return folders;
}

std::filesystem::path repositoryLibrary() {
  return findFolderAbove(QCoreApplication::applicationDirPath().toStdWString(), kAssetsLibrary);
}

std::vector<std::filesystem::path> contentLibrary() {
  return searchOrder(repositoryLibrary(), savedContentLibrary());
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
