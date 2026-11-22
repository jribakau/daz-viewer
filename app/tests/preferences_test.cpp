// File › Preferences: what it keeps in the settings, and the cache folder counted and cleared
#include "app/folders.hpp"
#include "app/preferences.hpp"
#include "engine/daz/disk_cache.hpp"

#include <gtest/gtest.h>

#include <QApplication>
#include <QSettings>
#include <QWidget>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <string>
#include <vector>

using namespace fv::app;

namespace {
// The one application widgets need, made on the test thread the first time a test asks (another file's
// tests may have made it first)
QApplication& application() {
  if(auto* made = qobject_cast<QApplication*>(QCoreApplication::instance()))
    return *made;
  static int          argc   = 1;
  static char         name[] = "fv_app_tests";
  static char*        argv[] = {name, nullptr};
  static QApplication app(argc, argv);
  return app;
}

// A folder of the test's own, emptied (ctest runs tests side by side, each its own)
std::filesystem::path folderOf(const std::string& test) {
  const std::filesystem::path folder = std::filesystem::path(testing::TempDir()) / "fv_preferences" / test;
  std::filesystem::remove_all(folder);
  std::filesystem::create_directories(folder);
  return folder;
}

void writeBytes(const std::filesystem::path& file, size_t bytes) {
  std::ofstream(file, std::ios::binary) << std::string(bytes, 'x');
}

// The settings a test's own, in an ini file in its folder, never the user's
class OwnSettings {
public:
  explicit OwnSettings(const std::string& test) {
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       QString::fromStdWString(folderOf(test + "_settings").wstring()));
    QCoreApplication::setOrganizationName(QStringLiteral("fv_app_tests"));
    QCoreApplication::setApplicationName(QString::fromStdString(test));
    QSettings().clear();
  }
};
}  // namespace

TEST(Preferences, TheCachesFilesAreCountedAndClearedAndNothingElseInItsFolder) {
  const std::filesystem::path folder = folderOf("cache");
  writeBytes(fv::daz::cacheFile(folder, "morphs", "a"), 100);
  writeBytes(fv::daz::cacheFile(folder, "fit", "b"), 50);
  std::filesystem::path writing = fv::daz::cacheFile(folder, "library", "c");
  writing += ".42-1.tmp";
  writeBytes(writing, 7);
  writeBytes(folder / "notes.txt", 1000);  // the user's, in a folder they chose
  std::filesystem::create_directories(folder / "below");
  writeBytes(fv::daz::cacheFile(folder / "below", "fit", "d"), 5);  // the cache keeps none below

  const CacheCount count = countCache(folder);
  EXPECT_EQ(count.files, 3u);
  EXPECT_EQ(count.bytes, 157u);
  const CacheCount left = clearCache(folder);
  EXPECT_EQ(left.files, 0u);
  EXPECT_EQ(countCache(folder).files, 0u);
  EXPECT_TRUE(std::filesystem::exists(folder / "notes.txt"));
  EXPECT_TRUE(std::filesystem::exists(fv::daz::cacheFile(folder / "below", "fit", "d")));
  // a folder that isn't there holds nothing, and clears to nothing
  EXPECT_EQ(countCache(folder / "missing").files, 0u);
  EXPECT_EQ(clearCache(folder / "missing").files, 0u);
}

TEST(Preferences, ACacheFileInUseIsLeftAndCounted) {
  const std::filesystem::path folder = folderOf("in use");
  const std::filesystem::path file   = fv::daz::cacheFile(folder, "morphs", "held");
  writeBytes(file, 10);
  {
    // held open without sharing its deletion, as another process reading it would
    std::ifstream held(file, std::ios::binary);
    ASSERT_TRUE(held.good());
    const CacheCount left = clearCache(folder);
    // Windows refuses to delete a file open without FILE_SHARE_DELETE: it stays, counted
    if(left.files > 0) {
      EXPECT_EQ(left.files, 1u);
      EXPECT_EQ(left.bytes, 10u);
      EXPECT_TRUE(std::filesystem::exists(file));
    }
  }
  clearCache(folder);
  EXPECT_FALSE(std::filesystem::exists(file));
}

TEST(Preferences, HowAssetsLoadIsKeptAndWhatIsntOfferedIsTheDefault) {
  OwnSettings                         own("loading");
  const fv::session::Session::Loading defaults;
  EXPECT_EQ(savedLoading(), defaults);  // none kept
  setSavedLoading({.maxTextureSize = 4096, .subdivision = 2});
  EXPECT_EQ(savedLoading().maxTextureSize, 4096u);
  EXPECT_EQ(savedLoading().subdivision, 2);
  // a size or a level not offered (a hand-edited file) is the default
  QSettings().setValue(QStringLiteral("daz/maxTextureSize"), 3000);
  QSettings().setValue(QStringLiteral("daz/subdivision"), 5);
  EXPECT_EQ(savedLoading(), defaults);
}

TEST(Preferences, TheInterfacesSizeIsOneOfferedElseWindowsOwn) {
  OwnSettings own("scale");
  EXPECT_EQ(savedInterfaceScale(), 1.0);
  setInterfaceScale(1.5);
  EXPECT_EQ(savedInterfaceScale(), 1.5);
  setInterfaceScale(1.0);  // as Windows has it: nothing kept
  EXPECT_FALSE(QSettings().contains(QStringLiteral("ui/scale")));
  QSettings().setValue(QStringLiteral("ui/scale"), 3.3);
  EXPECT_EQ(savedInterfaceScale(), 1.0);
}

TEST(Preferences, TheContentLibraryAndItsCacheAreKeptAndTheDefaultsStandInForNone) {
  OwnSettings own("library");
  EXPECT_TRUE(savedContentLibrary().empty());
  const std::vector<std::filesystem::path> folders = {folderOf("lib a"), folderOf("lib b")};
  setContentLibrary(folders);
  EXPECT_EQ(savedContentLibrary(), folders);
  EXPECT_EQ(contentLibrary(), searchOrder(repositoryLibrary(), folders));  // in search order, after the repository's
  setContentLibrary({});
  EXPECT_TRUE(savedContentLibrary().empty());
  EXPECT_EQ(contentLibrary(), searchOrder(repositoryLibrary(), {}));

  EXPECT_EQ(contentCache(), defaultContentCache());
  const std::filesystem::path moved = folderOf("cache moved");
  setContentCache(moved);
  EXPECT_EQ(contentCache(), moved);
  setContentCache({});  // the default again
  EXPECT_EQ(contentCache(), defaultContentCache());
  EXPECT_FALSE(QSettings().contains(QStringLiteral("daz/cache")));
}

TEST(Preferences, TheRepositorysLibraryIsSearchedFirstWhateverElseIsKept) {
  const std::filesystem::path repository = folderOf("search repository");
  const std::filesystem::path mine       = folderOf("search mine");
  // the old app's contentDirs: the products it installed, then the user's library
  EXPECT_EQ(searchOrder(repository, {mine}), (std::vector{repository, mine}));
  EXPECT_EQ(searchOrder(repository, {}), std::vector{repository});
  EXPECT_EQ(searchOrder({}, {mine}), std::vector{mine});
  // each folder once, however it is spelled: in other case, with a separator after it
  const std::filesystem::path shouted(QString::fromStdWString(repository.wstring()).toUpper().toStdWString());
  std::filesystem::path       slashed = mine;
  slashed += std::filesystem::path::preferred_separator;
  EXPECT_EQ(searchOrder(repository, {mine, shouted, slashed}), (std::vector{repository, mine}));
  // one that isn't there, by its name as Windows reads it
  EXPECT_TRUE(sameFolder("F:/gone/library", R"(f:\GONE\library\)"));
  EXPECT_FALSE(sameFolder("F:/gone/library", "F:/gone/other"));
}

TEST(Preferences, ClosingPreferencesWaitsForNoneOfTheCachesJobsAndDropsNone) {
  application();
  OwnSettings                 own("jobs");
  const std::filesystem::path cache = folderOf("jobs cache");
  writeBytes(fv::daz::cacheFile(cache, "morphs", "a"), 10);
  setContentCache(cache);
  QWidget    window;  // the main window, as it stands for the dialog
  CacheJobs& jobs = CacheJobs::of(window);
  EXPECT_EQ(&jobs, &CacheJobs::of(window));  // one a window

  // a job under way that the dialog's count waits behind, and the folder's clear behind that (a move's)
  std::promise<void>             release;
  const std::shared_future<void> released = release.get_future().share();
  jobs.post([released] { released.wait(); });
  const auto before = std::chrono::steady_clock::now();
  {
    PreferencesDialog dialog(window, {});
  }  // closed before its count is done: it waits for none of it
  EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(5));
  jobs.post([cache] { clearCache(cache); });
  release.set_value();
  std::promise<void> done;
  jobs.post([&done] { done.set_value(); });
  ASSERT_EQ(done.get_future().wait_for(std::chrono::seconds(30)), std::future_status::ready);
  EXPECT_EQ(countCache(cache).files, 0u);  // the clear asked for is done
  QCoreApplication::processEvents();       // the count, told to no dialog
}
