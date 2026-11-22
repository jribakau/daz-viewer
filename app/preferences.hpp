#pragma once

#include "engine/core/worker.hpp"
#include "engine/session/session.hpp"

#include <QDialog>

#include <cstdint>
#include <filesystem>
#include <functional>

class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;

namespace fv::app {

/// A cache folder's files (daz::isCacheFile's), as Preferences counts them, and their bytes
struct CacheCount {
  uint64_t files = 0;
  uint64_t bytes = 0;
};
/// Counts the cache's files in `folder`: nothing for one that isn't there
CacheCount countCache(const std::filesystem::path& folder);
/// Deletes the cache's files in `folder`, and nothing else it holds
/// @return those left: in use by another process, or not to be written
CacheCount clearCache(const std::filesystem::path& folder);

/// The interface's sizes Preferences offers over Windows' own scale (Qt's QT_SCALE_FACTOR), the first
/// as Windows has it
inline constexpr double kInterfaceScales[] = {1.0, 1.25, 1.5, 1.75, 2.0};
/// The interface's size as kept ("ui/scale"); 1 when none is, or one not offered
double savedInterfaceScale();
void   setInterfaceScale(double scale);
/// Before the QApplication is made, its names set: scales the interface as kept (Qt can't rescale a
/// window once it is up), unless the environment gives a scale of its own
void applyInterfaceScale();

/// The texture limits Preferences offers, pixels: the old app's Max texture size's
inline constexpr uint32_t kTextureSizes[] = {1024, 2048, 4096, 8192};
/// The most a SubD geometry is subdivided (the old app's Level 2, as DAZ Studio renders)
inline constexpr int kMostSubdivision = 2;
/// How DAZ assets are read as kept ("daz/maxTextureSize", "daz/subdivision"): the session's defaults for
/// what isn't kept, or is kept as what isn't offered
session::Session::Loading savedLoading();
void                      setSavedLoading(const session::Session::Loading& loading);

/// The cache's jobs Preferences asks for (counted, cleared), one at a time on a thread of their own that
/// is the window's, not the dialog's: a clear asked for is done once the dialog is closed, and closing it
/// waits for none. The window's going lets the job under way finish.
class CacheJobs final : public QObject {
  Q_OBJECT

public:
  /// `window`'s, made the first time it is asked for
  static CacheJobs& of(QObject& window);
  /// Runs `job` once those before it are done
  void post(std::function<void()> job) { m_worker.post(std::move(job)); }

private:
  explicit CacheJobs(QObject& window)
      : QObject(&window) {}

  core::Worker m_worker;
};

/// File › Preferences (the old app's PreferencesDialog.svelte, and its Render tab's Detail): how the app
/// works, not how the scene looks. The DAZ content library's folders in search order (added, removed,
/// moved, browsed in the Library), how its assets are read (the largest texture, the subdivision where a
/// scene doesn't say), the cache of what is slow to make of its files (its size, cleared, moved), and
/// the interface's size. Each is kept in the settings as it changes and applied at once, where it can
/// be: the library is indexed again and read from, what loads next is read as chosen; the interface's
/// size from the next start. The cache is counted and cleared on its window's CacheJobs.
class PreferencesDialog final : public QDialog {
  Q_OBJECT

public:
  /// What applies a change at once
  struct Hooks {
    std::function<void()> libraryChanged;  ///< the content library's folders, or its cache's, changed
    std::function<void(const session::Session::Loading&)> loadingChanged;
    std::function<void()>                                 browseLibrary;  ///< shows the Library
  };

  /// The dialog of `parent`, the window whose CacheJobs it gives the cache's jobs to
  PreferencesDialog(QWidget& parent, Hooks hooks);

private:
  /// Runs `work` on the cache's jobs, and `done` with what it came to, back here, unless the dialog has
  /// gone meanwhile
  void onJobs(std::function<CacheCount()> work, std::function<void(CacheCount)> done);
  /// The folders' list as the settings keep them, and its buttons as they apply
  void showFolders();
  /// Keeps the list's folders, and has them read
  void keepFolders(const std::vector<std::filesystem::path>& folders);
  /// Counts the cache's files on the worker, and shows them
  void countCacheFiles();
  /// Moves the cache to `folder` (empty: the default), clearing what it held where it was (the old app's)
  void moveCache(const std::filesystem::path& folder);

  Hooks        m_hooks;
  QListWidget* m_folders     = nullptr;
  int          m_firstSaved  = 0;  // m_folders' row of the first folder kept: 1 below the repository's
  QPushButton* m_remove      = nullptr;
  QPushButton* m_up          = nullptr;
  QPushButton* m_down        = nullptr;
  QComboBox*   m_textures    = nullptr;
  QComboBox*   m_subdivision = nullptr;
  QLabel*      m_cache       = nullptr;
  QPushButton* m_clear       = nullptr;
  QPushButton* m_default     = nullptr;
  bool         m_working     = false;  // a clear or a move's clear is under way
  uint64_t     m_inUse       = 0;      // files a clear left, said with the next count
  CacheJobs&   m_jobs;                 // the window's: they outlive the dialog
};

}  // namespace fv::app
