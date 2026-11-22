#include "app/frame_sequence.hpp"

#include "app/image_saver.hpp"
#include "app/timeline.hpp"
#include "engine/render/viewport.hpp"
#include "engine/session/session.hpp"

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
#include <QSpinBox>
#include <QStandardPaths>
#include <QStatusBar>

#include <algorithm>
#include <filesystem>
#include <utility>

namespace fv::app {

namespace {
// The settings' keys for what was last chosen
constexpr char kFpsKey[]    = "sequence/fps";
constexpr char kFormatKey[] = "sequence/format";
constexpr char kFolderKey[] = "sequence/folder";
// How often it looks how its frame is coming on: the session's and the viewport's state, cheap to read
constexpr int kStepMs = 100;
// How long a frame is waited for at each step before it is saved as it is (the turntable's): a still
// that never settles (Render › Keep drawing) still gives its frames
constexpr auto kStillTimeout = std::chrono::minutes(10);
// How long the status bar shows what came of it: long enough to read its folder
constexpr int kDoneNoteMs = 15000;
// The frame rates offered (the old app's 12, 24 and 30, and video's 25 and 60)
constexpr int kFpsChoices[] = {12, 24, 25, 30, 60};

// The formats offered, the first the default: the extension each file gets
struct Format {
  io::ImageFileFormat format;
  const char*         extension;
  const char*         label;
};
constexpr Format kFormats[] = {
    {io::ImageFileFormat::Png, "png", QT_TRANSLATE_NOOP("fv::app::FrameSequence", "PNG")},
    {io::ImageFileFormat::Jpeg, "jpg", QT_TRANSLATE_NOOP("fv::app::FrameSequence", "JPEG")},
    {io::ImageFileFormat::Exr, "exr", QT_TRANSLATE_NOOP("fv::app::FrameSequence", "OpenEXR, linear HDR")},
};

const char* extensionOf(io::ImageFileFormat format) {
  for(const Format& f : kFormats)
    if(f.format == format)
      return f.extension;
  return kFormats[0].extension;
}
}  // namespace

FrameSequence::FrameSequence(QMainWindow& window, session::Session& session, render::Viewport& viewport)
    : QObject(&window)
    , m_window(window)
    , m_session(session)
    , m_viewport(viewport) {
  connect(&m_timer, &QTimer::timeout, this, &FrameSequence::step);
}

FrameSequence::~FrameSequence() {
  m_timer.stop();
  m_writer.stop();
}

void FrameSequence::dialog() {
  if(running())
    return;
  if(!m_session.animated()) {
    QMessageBox::information(&m_window, tr("Save Animation Frames"),
                             tr("Nothing in the scene moves: a model's clip, a DAZ animation on a figure or a key gives "
                                "the frames to save."));
    return;
  }
  QSettings   settings;
  QDialog     ask(&m_window);
  const auto  playback = m_session.playback();
  const float end      = m_session.timelineEnd();
  ask.setWindowTitle(tr("Save Animation Frames"));
  auto* form = new QFormLayout(&ask);
  auto* fps  = new QComboBox(&ask);
  for(const int n : kFpsChoices)
    fps->addItem(tr("%1 fps").arg(n), n);
  fps->setCurrentIndex(std::max(0, fps->findData(settings.value(kFpsKey, int(std::lround(playback.fps))).toInt())));
  auto* first = new QSpinBox(&ask);
  auto* last  = new QSpinBox(&ask);
  auto* count = new QLabel(&ask);
  // the range in frames of the rate chosen: the whole timeline at first, a loop's last frame its first
  const auto ranged = [&, end, loop = playback.loop] {
    const int most = lastFrame(end, float(fps->currentData().toInt()), loop);
    first->setRange(0, most);
    last->setRange(0, most);
    last->setValue(most);
  };
  const auto counted = [&] {
    const int n = std::max(0, last->value() - first->value() + 1);
    count->setText(
        tr("%n frame(s), each refined to its still and saved as a numbered file in a folder you pick, at "
           "the view's size.",
           nullptr, n));
  };
  ranged();
  counted();
  connect(fps, &QComboBox::currentIndexChanged, &ask, [&] {
    ranged();
    counted();
  });
  connect(first, &QSpinBox::valueChanged, &ask, counted);
  connect(last, &QSpinBox::valueChanged, &ask, counted);
  auto* format = new QComboBox(&ask);
  for(const Format& f : kFormats)
    format->addItem(tr(f.label), QLatin1String(f.extension));
  format->setCurrentIndex(std::max(0, format->findData(settings.value(kFormatKey).toString())));
  form->addRow(new QLabel(tr("The timeline's frames, as the Animation tab plays them."), &ask));
  form->addRow(tr("Frame rate"), fps);
  form->addRow(tr("From frame"), first);
  form->addRow(tr("To frame"), last);
  form->addRow(tr("Format"), format);
  count->setWordWrap(true);
  form->addRow(count);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &ask);
  buttons->button(QDialogButtonBox::Ok)->setText(tr("Choose a folder…"));
  form->addRow(buttons);
  connect(buttons, &QDialogButtonBox::accepted, &ask, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &ask, &QDialog::reject);
  if(ask.exec() != QDialog::Accepted || last->value() < first->value())
    return;
  const QString folder = QFileDialog::getExistingDirectory(
      &m_window, tr("Folder for the animation's frames"),
      settings.value(kFolderKey, QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString());
  if(folder.isEmpty())
    return;
  const int  rate   = fps->currentData().toInt();
  const auto chosen = std::ranges::find(kFormats, format->currentData().toString(),
                                        [](const Format& f) { return QString::fromLatin1(f.extension); });
  settings.setValue(kFpsKey, rate);
  settings.setValue(kFormatKey, format->currentData());
  settings.setValue(kFolderKey, folder);
  // named for what it shows and when it was made, so one never stands in for the last by accident
  const std::string document = m_session.documentName();
  const QString     name =
      document.empty() ? QStringLiteral("scene") : QFileInfo(QString::fromStdString(document)).completeBaseName();
  start(folder, tr("%1-animation-%2").arg(name, QDateTime::currentDateTime().toString("yyyy-MM-dd hh.mm.ss")),
        frameTimes(first->value(), last->value(), float(rate)),
        chosen == std::end(kFormats) ? kFormats[0].format : chosen->format);
}

void FrameSequence::start(const QString& folder, const QString& base, std::vector<float> times, io::ImageFileFormat format) {
  if(running() || times.empty())
    return;
  const session::Session::Playback& playback = m_session.playback();
  m_timeBefore                               = playback.time;
  m_playingBefore                            = playback.playing;
  m_shownBefore                              = playback.shown;
  m_session.pause();
  m_times       = std::move(times);
  m_folder      = folder;
  m_base        = base;
  m_format      = format;
  m_frame       = 0;
  m_step        = Step::Seek;
  m_saved       = 0;
  m_unconverged = 0;
  m_cancelled   = false;
  LOGI("Animation frames: %zu into %s\n", m_times.size(), QDir::toNativeSeparators(folder).toStdString().c_str());
  if(!m_unattended) {
    m_progress = new QProgressDialog(tr("Showing…"), tr("Cancel"), 0, int(m_times.size()), &m_window);
    m_progress->setWindowTitle(tr("Save Animation Frames"));
    m_progress->setWindowModality(Qt::WindowModal);  // the scene is the sequence's while it runs
    m_progress->setMinimumDuration(0);
    m_progress->setAutoClose(false);
    m_progress->setAutoReset(false);
    connect(m_progress, &QProgressDialog::canceled, this, &FrameSequence::cancel);
    m_progress->show();
  }
  m_timer.start(kStepMs);
  step();
}

void FrameSequence::startWhenDrawn(const QString& folder, uint32_t frames) {
  m_whenDrawnFolder = folder;
  m_whenDrawnFrames = frames;
  m_timer.start(kStepMs);
}

void FrameSequence::step() {
  if(!running()) {
    const session::Session::SceneInfo& scene = m_session.sceneInfo();
    if(!m_whenDrawnFolder.isEmpty() && !scene.loading && scene.triangles > 0 && m_viewport.stats().samples > 0
       && m_session.animated())
      start(std::exchange(m_whenDrawnFolder, {}), QStringLiteral("frames"),
            frameTimes(0, int(m_whenDrawnFrames) - 1, m_session.playback().fps), io::ImageFileFormat::Png);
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
  const render::Viewport::Stats stats   = m_viewport.stats();
  const bool                    tooLong = std::chrono::steady_clock::now() - m_since >= kStillTimeout;
  switch(m_step) {
    case Step::Seek:
      if(m_progress) {
        m_progress->setValue(int(m_frame));
        m_progress->setLabelText(tr("Frame %1 of %2: showing…").arg(m_frame + 1).arg(m_times.size()));
      }
      m_session.seek(m_times[m_frame]);
      m_since = std::chrono::steady_clock::now();
      m_step  = Step::Drawing;
      break;
    case Step::Drawing:
      // its version drawn (or alike to the one drawn): the view sent again, so the frame presented next is
      // counted as this one's (Stats::inputSamples), its still then refined
      if(m_session.frameDrawn()) {
        m_shownFrom = stats.inputSamples;
        m_session.setView(m_session.document().stage.view);
        m_step = Step::Showing;
        if(m_progress)
          m_progress->setLabelText(tr("Frame %1 of %2: refining…").arg(m_frame + 1).arg(m_times.size()));
      } else if(tooLong)
        save();  // never drawn: what shows, all the same
      break;
    case Step::Showing:
      if(stats.inputSamples > m_shownFrom)
        m_step = Step::Refining;
      else if(tooLong)
        save();  // never presented (a minimised window): what shows, all the same
      break;
    case Step::Refining:
      // a picture held while a scene builds is idle too, but of the scene before
      if(stats.idle && !stats.held)
        save();
      else if(tooLong) {
        ++m_unconverged;
        save();
      }
      break;
    case Step::Saving:
      break;  // written() goes on
  }
}

void FrameSequence::save() {
  m_step = Step::Saving;
  if(m_progress)
    m_progress->setLabelText(tr("Frame %1 of %2: saving…").arg(m_frame + 1).arg(m_times.size()));
  const std::filesystem::path file = fileOf(m_frame).toStdWString();
  m_viewport.capture(captureKindOf(m_format), [this, file, format = m_format](render::Capture capture) {
    m_writer.post([this, file, format, read = std::move(capture)] {
      std::string error = writeCapture(file, format, read);
      QMetaObject::invokeMethod(this, [this, error = std::move(error)] { written(error); }, Qt::QueuedConnection);
    });
  });
}

void FrameSequence::written(const std::string& error) {
  if(!running())
    return;
  if(!error.empty()) {
    end(QDir::toNativeSeparators(fileOf(m_frame)).toStdString() + ": " + error);
    return;
  }
  ++m_saved;
  if(++m_frame >= m_times.size() || m_cancelled) {
    end({});
    return;
  }
  m_step = Step::Seek;
  step();
}

void FrameSequence::end(const std::string& error) {
  m_timer.stop();
  m_times.clear();
  // the timeline back where it stood, playing again if it played
  if(m_shownBefore)
    m_session.seek(m_timeBefore);
  else
    m_session.restPose();
  if(m_playingBefore)
    m_session.play();
  if(m_progress) {
    m_progress->disconnect(this);  // closed, it says it was cancelled
    m_progress->close();
    m_progress->deleteLater();
  }
  const QString folder = QDir::toNativeSeparators(m_folder);
  const QString saved  = (m_saved == 1 ? tr("1 frame in %1") : tr("%1 frames in %2").arg(m_saved)).arg(folder);
  QString       text;
  if(!error.empty())
    text = tr("The animation's frames stopped after %1: %2.").arg(saved, QString::fromStdString(error));
  else if(m_cancelled)
    text = tr("Animation frames cancelled: %1").arg(saved);
  else if(m_unconverged > 0)
    text = tr("Saved %1; %2 before they finished refining").arg(saved).arg(m_unconverged);
  else
    text = tr("Saved %1").arg(saved);
  if(m_unattended) {
    if(error.empty())
      LOGI("Animation frames: %s\n", text.toStdString().c_str());
    else
      LOGE("Animation frames: %s\n", text.toStdString().c_str());
  } else if(!error.empty())
    QMessageBox::warning(&m_window, tr("Save Animation Frames"), text);
  else
    m_window.statusBar()->showMessage(text, kDoneNoteMs);
  emit finished(m_saved, !error.empty());
}

QString FrameSequence::fileOf(size_t index) const {
  return frameFile(m_folder, m_base, int(index), int(m_times.size()), QLatin1String(extensionOf(m_format)));
}

}  // namespace fv::app
