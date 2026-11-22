#include "app/preferences.hpp"

#include "app/folders.hpp"
#include "engine/daz/disk_cache.hpp"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace fv::app {

namespace {
// The settings' keys
constexpr char kScaleKey[]       = "ui/scale";
constexpr char kTexturesKey[]    = "daz/maxTextureSize";
constexpr char kSubdivisionKey[] = "daz/subdivision";
// Qt's own scale, which the interface's size is given it as (its environment's, read as it starts)
constexpr char kQtScale[] = "QT_SCALE_FACTOR";
// A scale kept this close to one offered is that one: a double's rounding on its way through the settings
constexpr double kSameScale = 1e-3;
// The width the folders' list is given, px: a long path's
constexpr int kFoldersWidth = 460;

// The levels of subdivision offered, by their level (the old app's Render tab's)
const char* const kSubdivisionLabels[] = {
    QT_TRANSLATE_NOOP("fv::app::PreferencesDialog", "Off (the base mesh)"),
    QT_TRANSLATE_NOOP("fv::app::PreferencesDialog", "Level 1"),
    QT_TRANSLATE_NOOP("fv::app::PreferencesDialog", "Level 2 (as DAZ Studio renders)"),
};
static_assert(std::size(kSubdivisionLabels) == kMostSubdivision + 1);

QString sizeText(uint64_t bytes) {
  return QLocale().formattedDataSize(qint64(bytes), 1, QLocale::DataSizeTraditionalFormat);
}

QString nativeText(const std::filesystem::path& path) {
  return QDir::toNativeSeparators(QString::fromStdWString(path.wstring()));
}

// The cache's files directly in `folder` (it keeps no others, and none in folders below)
template <typename Visit>
void eachCacheFile(const std::filesystem::path& folder, Visit visit) {
  std::error_code unreadable;  // a folder that isn't there, or can't be read: nothing in it
  for(std::filesystem::directory_iterator it(folder, unreadable), end; !unreadable && it != end; it.increment(unreadable))
    if(std::error_code failed; it->is_regular_file(failed) && daz::isCacheFile(it->path()))
      visit(*it);
}
}  // namespace

CacheCount countCache(const std::filesystem::path& folder) {
  CacheCount count;
  eachCacheFile(folder, [&](const std::filesystem::directory_entry& file) {
    std::error_code unread;
    const uintmax_t size = file.file_size(unread);
    ++count.files;
    count.bytes += unread ? 0 : uint64_t(size);
  });
  return count;
}

CacheCount clearCache(const std::filesystem::path& folder) {
  CacheCount left;
  eachCacheFile(folder, [&](const std::filesystem::directory_entry& file) {
    std::error_code failed, unread;
    const uintmax_t size = file.file_size(unread);
    if(!std::filesystem::remove(file.path(), failed) || failed) {
      ++left.files;
      left.bytes += unread ? 0 : uint64_t(size);
    }
  });
  return left;
}

double savedInterfaceScale() {
  const double kept = QSettings().value(kScaleKey, kInterfaceScales[0]).toDouble();
  const auto   one =
      std::ranges::find_if(kInterfaceScales, [kept](double scale) { return std::abs(scale - kept) < kSameScale; });
  return one == std::end(kInterfaceScales) ? kInterfaceScales[0] : *one;
}

void setInterfaceScale(double scale) {
  QSettings settings;
  if(std::abs(scale - kInterfaceScales[0]) < kSameScale)
    settings.remove(kScaleKey);
  else
    settings.setValue(kScaleKey, scale);
}

void applyInterfaceScale() {
  const double scale = savedInterfaceScale();
  if(qEnvironmentVariableIsSet(kQtScale) || std::abs(scale - kInterfaceScales[0]) < kSameScale)
    return;
  qputenv(kQtScale, QByteArray::number(scale));
}

session::Session::Loading savedLoading() {
  const QSettings                 settings;
  const session::Session::Loading defaults;
  session::Session::Loading       loading = defaults;
  const uint32_t                  size    = settings.value(kTexturesKey, defaults.maxTextureSize).toUInt();
  if(std::ranges::contains(kTextureSizes, size))
    loading.maxTextureSize = size;
  bool      read  = false;
  const int level = settings.value(kSubdivisionKey, defaults.subdivision).toInt(&read);
  if(read && level >= 0 && level <= kMostSubdivision)
    loading.subdivision = level;
  return loading;
}

void setSavedLoading(const session::Session::Loading& loading) {
  QSettings settings;
  settings.setValue(kTexturesKey, loading.maxTextureSize);
  settings.setValue(kSubdivisionKey, loading.subdivision);
}

CacheJobs& CacheJobs::of(QObject& window) {
  if(auto* jobs = window.findChild<CacheJobs*>(Qt::FindDirectChildrenOnly))
    return *jobs;
  return *new CacheJobs(window);
}

PreferencesDialog::PreferencesDialog(QWidget& parent, Hooks hooks)
    : QDialog(&parent)
    , m_hooks(std::move(hooks))
    , m_jobs(CacheJobs::of(parent)) {
  setWindowTitle(tr("Preferences"));
  auto* column = new QVBoxLayout(this);

  // the content library
  auto* library = new QGroupBox(tr("DAZ content library"));
  auto* rows    = new QVBoxLayout(library);
  m_folders     = new QListWidget;
  m_folders->setMinimumWidth(kFoldersWidth);
  m_folders->setToolTip(tr("Searched in this order for what a scene or the Library asks for"));
  auto* add    = new QPushButton(tr("Add…"));
  m_remove     = new QPushButton(tr("Remove"));
  m_up         = new QPushButton(tr("Up"));
  m_down       = new QPushButton(tr("Down"));
  auto* browse = new QPushButton(tr("Browse"));
  browse->setToolTip(tr("Show the Library"));
  auto* buttons = new QHBoxLayout;
  for(QPushButton* button : {add, m_remove, m_up, m_down})
    buttons->addWidget(button);
  buttons->addStretch();
  buttons->addWidget(browse);
  auto* hint =
      new QLabel(tr("Where .duf figures, clothing, poses and their textures are found, in this order. The "
                    "repository's assets/daz above the app, where the old app installed products, is "
                    "always searched first."));
  hint->setWordWrap(true);
  hint->setEnabled(false);
  rows->addWidget(m_folders);
  rows->addLayout(buttons);
  rows->addWidget(hint);
  column->addWidget(library);

  // how assets are read
  auto*                           loading = new QGroupBox(tr("Loading"));
  auto*                           form    = new QFormLayout(loading);
  const session::Session::Loading kept    = savedLoading();
  m_textures                              = new QComboBox;
  for(const uint32_t size : kTextureSizes)
    m_textures->addItem(size == kTextureSizes[std::size(kTextureSizes) - 1] ? tr("%1 (full)").arg(size) : QString::number(size), size);
  m_textures->setCurrentIndex(std::max(0, m_textures->findData(kept.maxTextureSize)));
  m_textures->setToolTip(
      tr("The largest texture loaded. DAZ skin maps are 4K or 8K: 8K keeps their pores at full "
         "detail at four times the texture memory, 2048 keeps a figure within a few hundred MB "
         "of GPU memory, and a figure filling a 1080p view shows no difference."));
  m_subdivision = new QComboBox;
  for(int level = 0; level <= kMostSubdivision; ++level)
    m_subdivision->addItem(tr(kSubdivisionLabels[level]), level);
  m_subdivision->setCurrentIndex(std::max(0, m_subdivision->findData(kept.subdivision)));
  m_subdivision->setToolTip(
      tr("Catmull-Clark subdivision of DAZ SubD meshes (figures and most clothing), as DAZ Studio "
         "applies it, where a scene file doesn't say its own; the scene open takes it too. Each "
         "level has four times the polygons of the one before."));
  auto* applies = new QLabel(tr("Applies to what is loaded next."));
  applies->setEnabled(false);
  form->addRow(tr("Max texture size"), m_textures);
  form->addRow(tr("Subdivision"), m_subdivision);
  form->addRow(applies);
  column->addWidget(loading);

  // the cache
  auto* cache = new QGroupBox(tr("Cache"));
  cache->setToolTip(
      tr("What is slow to make of the content library's files, kept between runs: its morphs' indexes, "
         "what clothing is fitted by, the Library's index. Cleared, it is made again as files are read."));
  auto* cacheRows = new QVBoxLayout(cache);
  m_cache         = new QLabel;
  m_cache->setWordWrap(true);
  m_cache->setTextInteractionFlags(Qt::TextSelectableByMouse);
  m_clear    = new QPushButton(tr("Clear"));
  auto* move = new QPushButton(tr("Move…"));
  m_default  = new QPushButton(tr("Default"));
  m_default->setToolTip(tr("Back to the user's cache folder"));
  auto* cacheButtons = new QHBoxLayout;
  cacheButtons->addWidget(m_clear);
  cacheButtons->addWidget(move);
  cacheButtons->addWidget(m_default);
  cacheButtons->addStretch();
  cacheRows->addWidget(m_cache);
  cacheRows->addLayout(cacheButtons);
  column->addWidget(cache);

  // the interface
  auto* display = new QGroupBox(tr("Interface"));
  auto* sizes   = new QFormLayout(display);
  auto* scale   = new QComboBox;
  for(const double s : kInterfaceScales)
    scale->addItem(s == kInterfaceScales[0] ? tr("As Windows sets it") : tr("%1%").arg(std::lround(s * 100.0)), s);
  scale->setCurrentIndex(std::max(0, scale->findData(savedInterfaceScale())));
  scale->setToolTip(
      tr("The panels, menus and text larger than Windows' display scale makes them. The viewport draws at "
         "the display's own pixels whatever this is."));
  auto* restart = new QLabel(tr("Takes effect the next time Figure Viewer starts."));
  restart->setEnabled(false);
  sizes->addRow(tr("Size"), scale);
  sizes->addRow(restart);
  column->addWidget(display);

  auto* close = new QDialogButtonBox(QDialogButtonBox::Close);
  column->addWidget(close);
  connect(close, &QDialogButtonBox::rejected, this, &QDialog::reject);

  connect(add, &QPushButton::clicked, this, [this] {
    const QString chosen = QFileDialog::getExistingDirectory(this, tr("A DAZ content library folder"));
    if(chosen.isEmpty())
      return;
    std::vector<std::filesystem::path> folders = savedContentLibrary();
    const std::filesystem::path        folder(chosen.toStdWString());
    // one searched already (the repository's, or listed) stays where it is
    const std::filesystem::path repository = repositoryLibrary();
    const auto searched = [&](const std::filesystem::path& listed) { return sameFolder(listed, folder); };
    if((!repository.empty() && searched(repository)) || std::ranges::any_of(folders, searched))
      return;
    folders.push_back(folder);
    keepFolders(folders);
  });
  connect(m_remove, &QPushButton::clicked, this, [this] {
    std::vector<std::filesystem::path> folders = savedContentLibrary();
    if(const int row = m_folders->currentRow() - m_firstSaved; row >= 0 && size_t(row) < folders.size()) {
      folders.erase(folders.begin() + row);
      keepFolders(folders);
    }
  });
  const auto swap = [this](int by) {
    std::vector<std::filesystem::path> folders = savedContentLibrary();
    const int                          row     = m_folders->currentRow() - m_firstSaved;
    if(row < 0 || row + by < 0 || size_t(row + by) >= folders.size())
      return;
    std::swap(folders[size_t(row)], folders[size_t(row + by)]);
    keepFolders(folders);
    m_folders->setCurrentRow(m_firstSaved + row + by);
  };
  connect(m_up, &QPushButton::clicked, this, [swap] { swap(-1); });
  connect(m_down, &QPushButton::clicked, this, [swap] { swap(1); });
  connect(m_folders, &QListWidget::currentRowChanged, this, [this] { showFolders(); });
  connect(browse, &QPushButton::clicked, this, [this] {
    if(m_hooks.browseLibrary)
      m_hooks.browseLibrary();
  });
  const auto loadingChosen = [this] {
    const session::Session::Loading loading{.maxTextureSize = m_textures->currentData().toUInt(),
                                            .subdivision    = m_subdivision->currentData().toInt()};
    setSavedLoading(loading);
    if(m_hooks.loadingChanged)
      m_hooks.loadingChanged(loading);
  };
  connect(m_textures, &QComboBox::currentIndexChanged, this, loadingChosen);
  connect(m_subdivision, &QComboBox::currentIndexChanged, this, loadingChosen);
  connect(scale, &QComboBox::currentIndexChanged, this, [scale] { setInterfaceScale(scale->currentData().toDouble()); });
  connect(m_clear, &QPushButton::clicked, this, [this] {
    m_working = true;
    m_cache->setText(tr("Clearing…"));
    m_clear->setEnabled(false);
    onJobs([folder = contentCache()] { return clearCache(folder); },
           [this](CacheCount left) {
             m_working = false;
             m_inUse   = left.files;  // said with the count
             countCacheFiles();
           });
  });
  connect(move, &QPushButton::clicked, this, [this] {
    const QString chosen = QFileDialog::getExistingDirectory(this, tr("Folder for the cache"), nativeText(contentCache()));
    if(!chosen.isEmpty())
      moveCache(std::filesystem::path(chosen.toStdWString()));
  });
  connect(m_default, &QPushButton::clicked, this, [this] { moveCache({}); });

  showFolders();
  countCacheFiles();
}

void PreferencesDialog::onJobs(std::function<CacheCount()> work, std::function<void(CacheCount)> done) {
  // told through the jobs' own object, which lives while they run: the dialog may have gone by then
  m_jobs.post([jobs = &m_jobs, dialog = QPointer<PreferencesDialog>(this), work = std::move(work), done = std::move(done)] {
    const CacheCount count = work();
    QMetaObject::invokeMethod(
        jobs,
        [dialog, done, count] {
          if(dialog)
            done(count);
        },
        Qt::QueuedConnection);
  });
}

void PreferencesDialog::showFolders() {
  const std::vector<std::filesystem::path> folders    = savedContentLibrary();
  const std::filesystem::path              repository = repositoryLibrary();
  // the repository's first, always searched: neither removed nor moved
  QStringList rows;
  if(!repository.empty())
    rows << tr("%1 (the repository's, searched first)").arg(nativeText(repository));
  for(const std::filesystem::path& folder : folders)
    rows << nativeText(folder);
  m_firstSaved  = repository.empty() ? 0 : 1;
  const int row = m_folders->currentRow();
  if(m_folders->count() != int(rows.size()) || [&] {
       for(int i = 0; i < int(rows.size()); ++i)
         if(m_folders->item(i)->text() != rows[i])
           return true;
       return false;
     }()) {
    const QSignalBlocker quiet(m_folders);
    m_folders->clear();
    m_folders->addItems(rows);
    if(m_firstSaved > 0)
      m_folders->item(0)->setFlags(Qt::NoItemFlags);
    const int last = int(rows.size()) - 1;
    m_folders->setCurrentRow(last < m_firstSaved ? -1 : std::clamp(row, m_firstSaved, last));
  }
  const int  at    = m_folders->currentRow() - m_firstSaved;
  const bool saved = at >= 0 && size_t(at) < folders.size();
  m_remove->setEnabled(saved);
  m_up->setEnabled(saved && at > 0);
  m_down->setEnabled(saved && size_t(at) + 1 < folders.size());
}

void PreferencesDialog::keepFolders(const std::vector<std::filesystem::path>& folders) {
  setContentLibrary(folders);
  showFolders();
  if(m_hooks.libraryChanged)
    m_hooks.libraryChanged();
}

void PreferencesDialog::countCacheFiles() {
  const std::filesystem::path folder = contentCache();
  m_default->setEnabled(folder != defaultContentCache());
  if(m_working)
    return;
  m_cache->setText(tr("Counting what is in %1…").arg(nativeText(folder)));
  onJobs([folder] { return countCache(folder); },
         [this, folder](CacheCount count) {
           if(folder != contentCache() || m_working)
             return;  // moved, or being cleared, meanwhile: counted again
           QString text = tr("%n file(s), %1, in %2", nullptr, int(count.files)).arg(sizeText(count.bytes), nativeText(folder));
           if(const uint64_t inUse = std::exchange(m_inUse, 0); inUse > 0)
             text += tr(" (%n in use stayed: cleared once they're let go)", nullptr, int(inUse));
           m_cache->setText(text);
           m_clear->setEnabled(count.files > 0);
         });
}

void PreferencesDialog::moveCache(const std::filesystem::path& folder) {
  const std::filesystem::path from = contentCache();
  const std::filesystem::path to   = folder.empty() ? defaultContentCache() : folder;
  if(to == from)
    return;
  if(QMessageBox::question(
         this, tr("Move the cache"),
         tr("The cache moves to %1 at once. What it holds now is cleared, and made again as files are read.").arg(nativeText(to)))
     != QMessageBox::Yes)
    return;
  setContentCache(folder);
  m_working = true;
  m_cache->setText(tr("Moving…"));
  m_clear->setEnabled(false);
  // what the folder before held goes, as the old app's did, though the dialog is closed first; read from
  // the new one from now on
  onJobs([from] { return clearCache(from); },
         [this](CacheCount) {
           m_working = false;
           countCacheFiles();
         });
  if(m_hooks.libraryChanged)
    m_hooks.libraryChanged();
}

}  // namespace fv::app
