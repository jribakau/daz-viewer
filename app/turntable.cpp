#include "app/turntable.hpp"

#include "app/image_saver.hpp"
#include "engine/render/viewport.hpp"
#include "engine/session/session.hpp"
#include "engine/session/view_presets.hpp"

#include <nvutils/logger.hpp>

#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QMainWindow>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>

#include <algorithm>
#include <filesystem>
#include <utility>

namespace fv::app {

namespace {
// The settings' keys for what was last chosen
constexpr char kFramesKey[] = "turntable/frames";
constexpr char kFormatKey[] = "turntable/format";
constexpr char kFolderKey[] = "turntable/folder";
// How often the turntable looks how its frame is coming on: the viewport's stats, cheap to read
constexpr int kStepMs = 100;
// How long a frame's still is waited for before it is saved as it is (the old app's): a still that
// never settles (Render › Keep drawing) still gives its frames
constexpr auto kStillTimeout = std::chrono::minutes(10);
// How long the status bar shows what came of a turntable: long enough to read its folder
constexpr int kDoneNoteMs = 15000;
// A frame's number in its file's name: four digits at least, as the old app's frameFile
constexpr int kLeastFrameDigits = 4;

// The formats offered, the first the default: the extension each file gets
struct Format {
  io::ImageFileFormat format;
  const char*         extension;
  const char*         label;
};
constexpr Format kFormats[] = {
    {io::ImageFileFormat::Png, "png", QT_TRANSLATE_NOOP("fv::app::Turntable", "PNG")},
    {io::ImageFileFormat::Jpeg, "jpg", QT_TRANSLATE_NOOP("fv::app::Turntable", "JPEG")},
    {io::ImageFileFormat::Exr, "exr", QT_TRANSLATE_NOOP("fv::app::Turntable", "OpenEXR, linear HDR")},
};

const char* extensionOf(io::ImageFileFormat format) {
  for(const Format& f : kFormats)
    if(f.format == format)
      return f.extension;
  return kFormats[0].extension;
}
}  // namespace

Turntable::Turntable(QMainWindow& window, session::Session& session, render::Viewport& viewport)
    : QObject(&window)
    , m_window(window)
    , m_session(session)
    , m_viewport(viewport) {
  connect(&m_timer, &QTimer::timeout, this, &Turntable::step);
}

Turntable::~Turntable() {
  m_timer.stop();
  m_writer.stop();
}

void Turntable::dialog() {
  if(running())
    return;
  QSettings settings;
  QDialog   ask(&m_window);
  ask.setWindowTitle(tr("Save Turntable"));
  auto* form   = new QFormLayout(&ask);
  auto* frames = new QComboBox(&ask);
  for(const uint32_t n : kFrameChoices)
    frames->addItem(tr("%1 frames, %2° apart").arg(n).arg(360.0 / double(n), 0, 'g', 3), n);
  frames->setCurrentIndex(std::max(0, frames->findData(settings.value(kFramesKey, kDefaultFrames).toUInt())));
  auto* format = new QComboBox(&ask);
  for(const Format& f : kFormats)
    format->addItem(tr(f.label), QLatin1String(f.extension));
  format->setCurrentIndex(std::max(0, format->findData(settings.value(kFormatKey).toString())));
  form->addRow(new QLabel(tr("The view turned about its target, each frame refined to its still and saved as a "
                             "numbered file in a folder you pick, at the view's size."),
                          &ask));
  form->addRow(tr("Frames"), frames);
  form->addRow(tr("Format"), format);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &ask);
  buttons->button(QDialogButtonBox::Ok)->setText(tr("Choose a folder…"));
  form->addRow(buttons);
  connect(buttons, &QDialogButtonBox::accepted, &ask, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &ask, &QDialog::reject);
  if(ask.exec() != QDialog::Accepted)
    return;
  const QString folder = QFileDialog::getExistingDirectory(
      &m_window, tr("Folder for the turntable's frames"),
      settings.value(kFolderKey, QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString());
  if(folder.isEmpty())
    return;
  const uint32_t count  = frames->currentData().toUInt();
  const auto     chosen = std::ranges::find(kFormats, format->currentData().toString(),
                                            [](const Format& f) { return QString::fromLatin1(f.extension); });
  settings.setValue(kFramesKey, count);
  settings.setValue(kFormatKey, format->currentData());
  settings.setValue(kFolderKey, folder);
  // named for what it shows and when it was made, so one never stands in for the last by accident
  const std::string document = m_session.documentName();
  const QString     name =
      document.empty() ? QStringLiteral("scene") : QFileInfo(QString::fromStdString(document)).completeBaseName();
  start(folder, tr("%1-turntable-%2").arg(name, QDateTime::currentDateTime().toString("yyyy-MM-dd hh.mm.ss")), count,
        chosen == std::end(kFormats) ? kFormats[0].format : chosen->format);
}

void Turntable::start(const QString& folder, const QString& base, uint32_t frames, io::ImageFileFormat format) {
  if(running())
    return;
  m_before      = m_session.document().stage.view;
  m_views       = session::turntableViews(m_before, frames);
  m_folder      = folder;
  m_base        = base;
  m_format      = format;
  m_frame       = 0;
  m_step        = Step::Turn;
  m_saved       = 0;
  m_unconverged = 0;
  m_cancelled   = false;
  LOGI("Turntable: %zu frames into %s\n", m_views.size(), QDir::toNativeSeparators(folder).toStdString().c_str());
  if(!m_unattended) {
    m_progress = new QProgressDialog(tr("Turning…"), tr("Cancel"), 0, int(m_views.size()), &m_window);
    m_progress->setWindowTitle(tr("Save Turntable"));
    m_progress->setWindowModality(Qt::WindowModal);  // the view is the turntable's while it runs
    m_progress->setMinimumDuration(0);
    m_progress->setAutoClose(false);
    m_progress->setAutoReset(false);
    connect(m_progress, &QProgressDialog::canceled, this, &Turntable::cancel);
    m_progress->show();
  }
  m_timer.start(kStepMs);
  step();
}

void Turntable::startWhenDrawn(const QString& folder, uint32_t frames) {
  m_whenDrawnFolder = folder;
  m_whenDrawnFrames = frames;
  m_timer.start(kStepMs);
}

void Turntable::step() {
  if(!running()) {
    const session::Session::SceneInfo& scene = m_session.sceneInfo();
    if(!m_whenDrawnFolder.isEmpty() && !scene.loading && scene.triangles > 0 && m_viewport.stats().samples > 0)
      start(std::exchange(m_whenDrawnFolder, {}), QStringLiteral("turntable"), m_whenDrawnFrames, io::ImageFileFormat::Png);
    return;
  }
  if(const std::string failure = m_viewport.failure(); !failure.empty()) {
    end("the viewport stopped drawing: " + failure);
    return;
  }
  if(m_cancelled && m_step != Step::Saving) {
    end({});
    return;
  }
  const render::Viewport::Stats stats = m_viewport.stats();
  switch(m_step) {
    case Step::Turn:
      if(m_progress) {
        m_progress->setValue(int(m_frame));
        m_progress->setLabelText(tr("Frame %1 of %2: refining…").arg(m_frame + 1).arg(m_views.size()));
      }
      // the frame drawn with this view is the one the stage's next present counts (Stats::inputSamples)
      m_drawnFrom = stats.inputSamples;
      m_session.showView(m_views[m_frame]);
      m_since = std::chrono::steady_clock::now();
      m_step  = Step::Drawing;
      break;
    case Step::Drawing:
      if(stats.inputSamples > m_drawnFrom)
        m_step = Step::Refining;
      else if(std::chrono::steady_clock::now() - m_since >= kStillTimeout)
        save();  // never drawn (a minimised window): what shows, all the same
      break;
    case Step::Refining:
      // a picture held while a scene builds is idle too, but of the view before: the view's still comes
      // once the build lands
      if(stats.idle && !stats.held)
        save();
      else if(std::chrono::steady_clock::now() - m_since >= kStillTimeout) {
        ++m_unconverged;
        save();
      }
      break;
    case Step::Saving:
      break;  // written() goes on
  }
}

void Turntable::save() {
  m_step = Step::Saving;
  if(m_progress)
    m_progress->setLabelText(tr("Frame %1 of %2: saving…").arg(m_frame + 1).arg(m_views.size()));
  const std::filesystem::path file = fileOf(m_frame).toStdWString();
  m_viewport.capture(captureKindOf(m_format), [this, file, format = m_format](render::Capture capture) {
    m_writer.post([this, file, format, read = std::move(capture)] {
      std::string error = writeCapture(file, format, read);
      QMetaObject::invokeMethod(this, [this, error = std::move(error)] { written(error); }, Qt::QueuedConnection);
    });
  });
}

void Turntable::written(const std::string& error) {
  if(!running())
    return;
  if(!error.empty()) {
    end(QDir::toNativeSeparators(fileOf(m_frame)).toStdString() + ": " + error);
    return;
  }
  ++m_saved;
  if(++m_frame >= m_views.size() || m_cancelled) {
    end({});
    return;
  }
  m_step = Step::Turn;
  step();
}

void Turntable::end(const std::string& error) {
  m_timer.stop();
  m_views.clear();
  m_session.showView(m_before);
  if(m_progress) {
    m_progress->disconnect(this);  // closed, it says it was cancelled
    m_progress->close();
    m_progress->deleteLater();
  }
  const QString folder = QDir::toNativeSeparators(m_folder);
  const QString saved  = (m_saved == 1 ? tr("1 frame in %1") : tr("%1 frames in %2").arg(m_saved)).arg(folder);
  QString       text;
  if(!error.empty())
    text = tr("The turntable stopped after %1: %2.").arg(saved, QString::fromStdString(error));
  else if(m_cancelled)
    text = tr("Turntable cancelled: %1").arg(saved);
  else if(m_unconverged > 0)
    text = tr("Saved %1; %2 before they finished refining").arg(saved).arg(m_unconverged);
  else
    text = tr("Saved %1").arg(saved);
  if(m_unattended) {
    if(error.empty())
      LOGI("Turntable: %s\n", text.toStdString().c_str());
    else
      LOGE("Turntable: %s\n", text.toStdString().c_str());
  } else if(!error.empty())
    QMessageBox::warning(&m_window, tr("Save Turntable"), text);
  else
    m_window.statusBar()->showMessage(text, kDoneNoteMs);
  emit finished(m_saved, !error.empty());
}

QString Turntable::fileOf(size_t index) const {
  const int digits = std::max(kLeastFrameDigits, int(QString::number(m_views.size()).size()));
  return QDir(m_folder).filePath(
      QStringLiteral("%1_%2.%3").arg(m_base).arg(index + 1, digits, 10, QLatin1Char('0')).arg(QLatin1String(extensionOf(m_format))));
}

}  // namespace fv::app
