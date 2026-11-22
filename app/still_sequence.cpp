#include "app/still_sequence.hpp"

#include "app/image_saver.hpp"
#include "app/notices.hpp"
#include "app/timeline.hpp"
#include "engine/render/viewport.hpp"
#include "engine/session/session.hpp"

#include <nvutils/logger.hpp>

#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMainWindow>
#include <QProgressDialog>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <utility>

namespace fv::app {

namespace {
// How often a sequence looks how its frame is coming on: the session's and the viewport's state, cheap to read
constexpr int kStepMs = 100;
// How long a frame is waited for at each step before it is saved as it is (the old app's): a still that
// never settles (Render › Keep drawing) still gives its frames
constexpr auto kStillTimeout = std::chrono::minutes(10);
// How long a notice says what came of a sequence: long enough to read its folder (the old app's 15 s
// for one stopped short, its 10 s for a picture saved before it was done)
constexpr auto kDoneNote = std::chrono::seconds(15);

// The formats offered, the first the default: the extension each file gets
struct Format {
  io::ImageFileFormat format;
  const char*         extension;
  const char*         label;
};
constexpr Format kFormats[] = {
    {io::ImageFileFormat::Png, "png", QT_TRANSLATE_NOOP("fv::app::StillSequence", "PNG")},
    {io::ImageFileFormat::Jpeg, "jpg", QT_TRANSLATE_NOOP("fv::app::StillSequence", "JPEG")},
    {io::ImageFileFormat::Exr, "exr", QT_TRANSLATE_NOOP("fv::app::StillSequence", "OpenEXR, linear HDR")},
};
}  // namespace

StillSequence::StillSequence(QMainWindow& window, session::Session& session, render::Viewport& viewport, Words words)
    : QObject(&window)
    , m_window(window)
    , m_session(session)
    , m_viewport(viewport)
    , m_words(std::move(words)) {
  connect(&m_timer, &QTimer::timeout, this, &StillSequence::step);
}

StillSequence::~StillSequence() {
  m_timer.stop();
  m_writer.stop();
}

QComboBox* StillSequence::formatBox(const QString& chosen, QWidget* parent) {
  auto* box = new QComboBox(parent);
  for(const Format& f : kFormats)
    box->addItem(tr(f.label), QLatin1String(f.extension));
  box->setCurrentIndex(std::max(0, box->findData(chosen)));
  return box;
}

io::ImageFileFormat StillSequence::formatOf(const QComboBox& box) {
  const auto chosen = std::ranges::find(kFormats, box.currentData().toString(),
                                        [](const Format& f) { return QString::fromLatin1(f.extension); });
  return chosen == std::end(kFormats) ? kFormats[0].format : chosen->format;
}

const char* StillSequence::extensionOf(io::ImageFileFormat format) {
  for(const Format& f : kFormats)
    if(f.format == format)
      return f.extension;
  return kFormats[0].extension;
}

void StillSequence::waitForScene() {
  m_timer.start(kStepMs);
}

bool StillSequence::sceneShown() const {
  const session::Session::SceneInfo& scene = m_session.sceneInfo();
  return !scene.loading && scene.triangles > 0 && m_viewport.stats().samples > 0;
}

QString StillSequence::baseName(const QString& kind) const {
  const std::string document = m_session.documentName();
  const QString     name =
      document.empty() ? QStringLiteral("scene") : QFileInfo(QString::fromStdString(document)).completeBaseName();
  return QStringLiteral("%1-%2-%3").arg(name, kind, QDateTime::currentDateTime().toString("yyyy-MM-dd hh.mm.ss"));
}

QString StillSequence::askFolder(const QString& caption, const char* key) const {
  QSettings     settings;
  const QString folder = QFileDialog::getExistingDirectory(
      &m_window, caption, settings.value(key, QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString());
  if(!folder.isEmpty())
    settings.setValue(key, folder);
  return folder;
}

void StillSequence::beginOne(const QString& file, io::ImageFileFormat format) {
  if(running())
    return;
  const QFileInfo info(file);
  m_single = file;
  begin(info.absolutePath(), info.completeBaseName(), 1, format);
}

void StillSequence::begin(const QString& folder, const QString& base, size_t count, io::ImageFileFormat format) {
  if(running() || count == 0)
    return;
  m_drawnAt     = std::exchange(m_pictureSize, std::nullopt);
  m_count       = count;
  m_folder      = folder;
  m_base        = base;
  m_format      = format;
  m_frame       = 0;
  m_step        = Step::Put;
  m_saved       = 0;
  m_unconverged = 0;
  m_cancelled   = false;
  // the timeline stopped while it runs (the old app's sequencePlayback): played on, each of its frames would
  // draw the scene again and start the still over, so none would finish refining. It plays on once it ends.
  m_resume = m_session.playback().playing;
  m_session.pause();
  LOGI("%s: %zu frames into %s%s\n", m_words.log.c_str(), m_count, QDir::toNativeSeparators(folder).toStdString().c_str(),
       m_drawnAt ? QStringLiteral(", %1 x %2").arg(m_drawnAt->width()).arg(m_drawnAt->height()).toStdString().c_str() : "");
  // at a size of its own from its first frame: the view goes on at its own once it ends
  if(m_drawnAt)
    m_viewport.setPictureSize(VkExtent2D{uint32_t(m_drawnAt->width()), uint32_t(m_drawnAt->height())});
  // only its stills are looked at: a hair settles out of sight, quickest, not drawn as it moves
  m_viewport.setUnwatched(true);
  if(!m_unattended) {
    m_progress = new QProgressDialog(m_words.putting, tr("Cancel"), 0, int(m_count), &m_window);
    m_progress->setWindowTitle(m_words.title);
    m_progress->setWindowModality(Qt::WindowModal);  // the view and the scene are the sequence's while it runs
    m_progress->setMinimumDuration(0);
    m_progress->setAutoClose(false);
    m_progress->setAutoReset(false);
    connect(m_progress, &QProgressDialog::canceled, this, &StillSequence::cancel);
    m_progress->show();
  }
  m_timer.start(kStepMs);
  step();
}

void StillSequence::step() {
  if(!running()) {
    waiting();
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
  // the picture's images couldn't be made at its size
  if(m_drawnAt && stats.pictureFailed) {
    end(QStringLiteral("the GPU hasn't the memory for a %1 × %2 picture")
            .arg(m_drawnAt->width())
            .arg(m_drawnAt->height())
            .toStdString());
    return;
  }
  const bool atItsSize =
      !m_drawnAt || (int(stats.pictureWidth) == m_drawnAt->width() && int(stats.pictureHeight) == m_drawnAt->height());
  const auto tooLong = [this] { return std::chrono::steady_clock::now() - m_since >= kStillTimeout; };
  const auto said    = [this](const QString& doing) {
    if(m_progress)
      m_progress->setLabelText(!m_single.isEmpty() ? doing : tr("Frame %1 of %2: %3").arg(m_frame + 1).arg(m_count).arg(doing));
  };
  switch(m_step) {
    case Step::Put:
      if(m_progress)
        m_progress->setValue(int(m_frame));
      said(tr("showing…"));
      // the frame presented after it is put is the one it counts (Stats::inputSamples)
      m_shownFrom = stats.inputSamples;
      m_waited    = false;
      put(m_frame);
      m_since = std::chrono::steady_clock::now();
      m_step  = Step::Drawing;
      [[fallthrough]];
    case Step::Drawing:
      // stopped playing as it began, the frame shown last may still be on its way to the viewport
      if(!drawn() || (m_resume && m_frame == 0 && !m_session.frameDrawn())) {
        m_waited = true;
        if(tooLong())
          save();  // never drawn: what shows, all the same
        break;
      }
      // drawn since it was put (a figure reshaped, the scene built): the view sent again, so the frame
      // presented next is counted as this one's
      if(m_waited) {
        m_shownFrom = m_viewport.stats().inputSamples;
        m_session.showView(m_session.document().stage.view);
      }
      said(tr("refining…"));
      m_step = Step::Showing;
      break;
    case Step::Showing:
      if(stats.inputSamples > m_shownFrom && atItsSize)
        m_step = Step::Refining;
      else if(tooLong())
        save();  // never presented: what shows, all the same
      break;
    case Step::Refining:
      // how far its still has come
      if(stats.maxSamples > 0)
        said(tr("refining, %1 of %2 samples…").arg(stats.samples).arg(stats.maxSamples));
      // a picture held while a scene builds is idle too, but of the scene before: its still comes once the
      // build lands
      if(stats.idle && !stats.held && atItsSize)
        save();
      else if(tooLong()) {
        ++m_unconverged;
        save();
      }
      break;
    case Step::Saving:
      break;  // written() goes on
  }
}

void StillSequence::save() {
  m_step = Step::Saving;
  if(m_progress)
    m_progress->setLabelText(tr("Frame %1 of %2: saving…").arg(m_frame + 1).arg(m_count));
  const std::filesystem::path file = fileOf(m_frame).toStdWString();
  m_viewport.capture(captureKindOf(m_format), [this, file, format = m_format](render::Capture capture) {
    m_writer.post([this, file, format, read = std::move(capture)] {
      std::string error = writeCapture(file, format, read);
      const QSize size(int(read.width), int(read.height));
      QMetaObject::invokeMethod(
          this,
          [this, error = std::move(error), size] {
            m_lastSize = size;
            written(error);
          },
          Qt::QueuedConnection);
    });
  });
}

void StillSequence::written(const std::string& error) {
  if(!running())
    return;
  if(!error.empty()) {
    end(QDir::toNativeSeparators(fileOf(m_frame)).toStdString() + ": " + error);
    return;
  }
  ++m_saved;
  if(++m_frame >= m_count || m_cancelled) {
    end({});
    return;
  }
  m_step = Step::Put;
  step();
}

void StillSequence::end(const std::string& error) {
  m_timer.stop();
  m_count = 0;
  putBack();
  if(std::exchange(m_resume, false))
    m_session.play();  // from where putBack left it
  if(std::exchange(m_drawnAt, std::nullopt))
    m_viewport.setPictureSize(std::nullopt);  // the view's size and framing again
  m_viewport.setUnwatched(false);
  if(m_progress) {
    m_progress->disconnect(this);  // closed, it says it was cancelled
    m_progress->close();
    m_progress->deleteLater();
  }
  const QString folder = QDir::toNativeSeparators(m_folder);
  const QString saved  = !m_single.isEmpty() ? QDir::toNativeSeparators(m_single) :
                         m_saved == 1        ? tr("1 frame in %1").arg(folder) :
                                               tr("%1 frames in %2").arg(m_saved).arg(folder);
  QString       text;
  // as the old app's export told them: an error stays until dismissed, as does a picture saved before
  // it was done; a cancel is a warning
  NoticeKind kind = NoticeKind::Info;
  if(!error.empty()) {
    text = m_words.stopped.arg(saved, QString::fromStdString(error));
    kind = NoticeKind::Error;
  } else if(m_cancelled) {
    text = m_words.cancelled.arg(saved);
    kind = NoticeKind::Warning;
  } else if(!m_single.isEmpty()) {
    text = m_lastSize.isEmpty() ? tr("Saved %1").arg(saved) :
                                  tr("Saved %1 (%2 × %3)").arg(saved).arg(m_lastSize.width()).arg(m_lastSize.height());
    if(m_unconverged > 0) {
      text += tr(" before the image finished refining");
      kind = NoticeKind::Error;
    }
  } else if(m_unconverged > 0) {
    text = tr("Saved %1; %2 before they finished refining").arg(saved).arg(m_unconverged);
    kind = NoticeKind::Error;
  } else
    text = tr("Saved %1").arg(saved);
  if(m_unattended) {
    if(error.empty())
      LOGI("%s: %s\n", m_words.log.c_str(), text.toStdString().c_str());
    else
      LOGE("%s: %s\n", m_words.log.c_str(), text.toStdString().c_str());
  } else
    notify(m_window, text, kind, kDoneNote);
  m_single = {};
  emit finished(m_saved, !error.empty());
}

QString StillSequence::fileOf(size_t index) const {
  if(!m_single.isEmpty())
    return m_single;
  return frameFile(m_folder, m_base, int(index), int(m_count), QLatin1String(extensionOf(m_format)));
}

}  // namespace fv::app
