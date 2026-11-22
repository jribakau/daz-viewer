#include "app/frame_sequence.hpp"

#include "app/timeline.hpp"
#include "engine/session/session.hpp"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QMainWindow>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fv::app {

namespace {
// The settings' keys for what was last chosen
constexpr char kFpsKey[]    = "sequence/fps";
constexpr char kFormatKey[] = "sequence/format";
constexpr char kFolderKey[] = "sequence/folder";
// The rate offered first: the old app's Clip sequence's 24, film's
constexpr int kDefaultSequenceFps = 24;
}  // namespace

FrameSequence::FrameSequence(QMainWindow& window, session::Session& session, render::Viewport& viewport)
    : StillSequence(window,
                    session,
                    viewport,
                    {.title     = tr("Save Animation Frames"),
                     .putting   = tr("Showing…"),
                     .stopped   = tr("The animation's frames stopped after %1: %2."),
                     .cancelled = tr("Animation frames cancelled: %1"),
                     .log       = "Animation frames"}) {}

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
  const float end = m_session.timelineEnd();
  ask.setWindowTitle(tr("Save Animation Frames"));
  auto* form = new QFormLayout(&ask);
  auto* fps  = new QComboBox(&ask);
  for(const int n : kFrameRates)
    fps->addItem(tr("%1 fps").arg(n), n);
  fps->setCurrentIndex(std::max(0, fps->findData(settings.value(kFpsKey, kDefaultSequenceFps).toInt())));
  auto* first = new QSpinBox(&ask);
  auto* last  = new QSpinBox(&ask);
  auto* count = new QLabel(&ask);
  // the range in frames of the rate chosen: the whole timeline at first
  const auto ranged = [&, end] {
    const int most = sequenceFrames(end, float(fps->currentData().toInt())) - 1;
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
  QComboBox* format = formatBox(settings.value(kFormatKey).toString(), &ask);
  form->addRow(new QLabel(tr("The timeline's frames, as the Animation tab plays them: its length divided evenly, "
                             "its end left out (a loop's last frame is its first)."),
                          &ask));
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
  const QString folder = askFolder(tr("Folder for the animation's frames"), kFolderKey);
  if(folder.isEmpty())
    return;
  const int rate = fps->currentData().toInt();
  settings.setValue(kFpsKey, rate);
  settings.setValue(kFormatKey, format->currentData());
  start(folder, baseName(tr("animation")),
        sequenceTimes(first->value(), last->value(), end, sequenceFrames(end, float(rate))), formatOf(*format));
}

void FrameSequence::start(const QString& folder, const QString& base, std::vector<float> times, io::ImageFileFormat format) {
  if(running() || times.empty())
    return;
  const session::Session::Playback& playback = m_session.playback();
  m_timeBefore                               = playback.time;
  m_playingBefore                            = playback.playing;
  m_shownBefore                              = playback.shown;
  m_session.pause();
  m_times = std::move(times);
  begin(folder, base, m_times.size(), format);
}

void FrameSequence::startWhenDrawn(const QString& folder, uint32_t frames) {
  m_whenDrawnFolder = folder;
  m_whenDrawnFrames = frames;
  waitForScene();
}

void FrameSequence::put(size_t index) {
  m_session.seek(m_times[index]);
}

bool FrameSequence::drawn() const {
  return m_session.frameDrawn();
}

void FrameSequence::putBack() {
  m_times.clear();
  // the timeline back where it stood, playing again if it played
  if(m_shownBefore)
    m_session.seek(m_timeBefore);
  else
    m_session.restPose();
  if(m_playingBefore)
    m_session.play();
}

void FrameSequence::waiting() {
  if(m_whenDrawnFolder.isEmpty() || !sceneShown() || !m_session.animated())
    return;
  const float end    = m_session.timelineEnd();
  const int   frames = sequenceFrames(end, m_session.playback().fps);
  const int   last   = std::min(frames, int(m_whenDrawnFrames)) - 1;
  start(std::exchange(m_whenDrawnFolder, {}), QStringLiteral("frames"), sequenceTimes(0, last, end, frames),
        io::ImageFileFormat::Png);
}

}  // namespace fv::app
