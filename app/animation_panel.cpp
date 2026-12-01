#include "app/animation_panel.hpp"

#include "app/folders.hpp"
#include "app/morph_list.hpp"
#include "app/notices.hpp"
#include "app/section.hpp"
#include "app/timeline.hpp"
#include "engine/daz/gait.hpp"
#include "engine/daz/library.hpp"
#include "engine/daz/pose_clip.hpp"
#include "engine/session/session.hpp"

#include <nvutils/logger.hpp>

#include <QCheckBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <format>

namespace fv::app {

namespace {
// How often the timeline is moved on while it plays, ms: a display's frame at 60 Hz (the session moves
// it only once the frame before is drawn)
constexpr int kTickMs = 16;
// How far apart the slider's frames are sent at most while it is dragged, ms: a display's frame
constexpr int kScrubMs = 16;
// The key strip: its height, how near a click must be to a key to pick it, a key's mark, and the width
// of the line at the time shown, px
constexpr int kStripHeight = 30;
constexpr int kStripWidth  = 200;
constexpr int kGrabPx      = 5;
constexpr int kKeyHalf     = 4;
constexpr int kTimeLinePx  = 2;
// How many rows of clips the list shows before it scrolls
constexpr int kClipRows = 5;
// The time slider's steps a second: a millisecond each, the old app's Time slider's step
constexpr int kSliderPerSecond = 1000;
// The playback options a slider and a choice offer: speed from a tenth to twice real time (the old
// app's), the timeline's length in seconds
const Range kSpeedRange{.min = 0.1, .max = 2.0, .step = 0.05, .decimals = 2, .unit = QStringLiteral("×")};
const Range kLengthRange{.min = 0.1, .max = 3600.0, .step = 1.0, .decimals = 1, .unit = QStringLiteral("s")};
// What the settings keep: the user's last Play or Pause, which a scene opened follows (the old app's
// --animPlay, on at first), and auto-key
constexpr char kPlayKey[]    = "animation/play";
constexpr char kAutoKeyKey[] = "animation/autoKey";
// A listed clip that is a figure's DAZ animation, not one of its model's
constexpr int32_t kFigureClip = -1;
// How often an unattended run looks whether its scene is drawn, ms
constexpr int kWhenDrawnMs = 100;

QToolButton* toolButton(const QString& text, const QString& tip) {
  auto* button = new QToolButton;
  button->setText(text);
  button->setToolTip(tip);
  button->setAutoRaise(true);
  return button;
}

// A time as the slider's steps, and back
int sliderOf(float time) {
  return int(std::lround(double(time) * kSliderPerSecond));
}
float timeOfSlider(int value) {
  return float(double(value) / kSliderPerSecond);
}

// Whether two times are one key's
bool sameKey(float a, float b) {
  return std::abs(a - b) <= scene::kSameKeyTime;
}
}  // namespace

KeyStrip::KeyStrip() {
  setMouseTracking(false);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  setToolTip(
      tr("The timeline: click to go to a time, drag to scrub; a key's mark picks it, and dragged moves it to "
         "another frame"));
}

QSize KeyStrip::sizeHint() const {
  return {kStripWidth, kStripHeight};
}

QSize KeyStrip::minimumSizeHint() const {
  return {kStripWidth / 2, kStripHeight};
}

void KeyStrip::show(std::vector<float> keys, float time, float end, float fps) {
  m_keys = std::move(keys);
  m_time = time;
  m_end  = end;
  m_fps  = fps;
  if(m_picked && !keyNear(m_keys, *m_picked, onKeyWithin(m_fps)))
    m_picked.reset();  // taken off since
  update();
}

float KeyStrip::timeAt(int x) const {
  return std::min(onFrame(timeOfX(x, m_end, width()), m_fps), m_end);
}

void KeyStrip::paintEvent(QPaintEvent*) {
  QPainter        painter(this);
  const QPalette& colors = palette();
  const QRect     strip  = rect().adjusted(0, kKeyHalf, -1, -kKeyHalf);
  painter.fillRect(strip, colors.base());
  painter.setPen(colors.mid().color());
  painter.drawRect(strip);
  if(!(m_end > 0.0f))
    return;
  // a tick a second
  for(int second = 1; float(second) < m_end; ++second) {
    const int x = xOfTime(float(second), m_end, width());
    painter.drawLine(x, strip.bottom() - kKeyHalf, x, strip.bottom());
  }
  // the keys, the one picked lit, the one dragged where it would go
  painter.setRenderHint(QPainter::Antialiasing);
  const int middle = strip.center().y();
  for(const float key : m_keys) {
    const bool  dragged = m_dragFrom && sameKey(*m_dragFrom, key);
    const float at      = dragged ? m_dragTo : key;
    const int   x       = xOfTime(at, m_end, width());
    const bool  lit     = dragged || (m_picked && sameKey(*m_picked, key));
    painter.setPen(colors.text().color());
    painter.setBrush(lit ? colors.highlight() : colors.button());
    const QPointF diamond[] = {{double(x), double(middle - kKeyHalf)},
                               {double(x + kKeyHalf), double(middle)},
                               {double(x), double(middle + kKeyHalf)},
                               {double(x - kKeyHalf), double(middle)}};
    painter.drawPolygon(diamond, 4);
  }
  // the time shown
  painter.setPen(QPen(colors.highlight().color(), kTimeLinePx));
  const int x = xOfTime(m_time, m_end, width());
  painter.drawLine(x, rect().top(), x, rect().bottom());
}

void KeyStrip::mousePressEvent(QMouseEvent* event) {
  if(event->button() != Qt::LeftButton || !(m_end > 0.0f))
    return;
  const float time = timeOfX(int(event->position().x()), m_end, width());
  const float grab = float(kGrabPx) * m_end / float(std::max(width(), 1));
  const auto  key  = keyNear(m_keys, time, grab);
  m_picked         = key;
  m_dragFrom       = key;
  m_dragTo         = key.value_or(0.0f);
  m_scrubbing      = !key;
  if(m_scrubbing && onSeek)
    onSeek(timeAt(int(event->position().x())));
  update();
}

void KeyStrip::mouseMoveEvent(QMouseEvent* event) {
  if(m_dragFrom) {
    m_dragTo = timeAt(int(event->position().x()));
    update();
  } else if(m_scrubbing && onSeek)
    onSeek(timeAt(int(event->position().x())));
}

void KeyStrip::mouseReleaseEvent(QMouseEvent*) {
  if(m_dragFrom && !sameKey(m_dragTo, *m_dragFrom) && onMove) {
    const float from = *m_dragFrom;
    m_picked         = m_dragTo;
    m_dragFrom.reset();
    onMove(from, m_dragTo);
  }
  m_dragFrom.reset();
  m_scrubbing = false;
  update();
}

AnimationPanel::AnimationPanel(session::Session& session, std::function<void()> renderFrames, std::function<void()> walk)
    : m_session(session)
    , m_renderFrames(std::move(renderFrames))
    , m_walkByKeys(std::move(walk)) {
  const QSettings saved;
  m_session.setPlayOnOpen(saved.value(kPlayKey, true).toBool());
  m_session.setAutoKey(saved.value(kAutoKeyKey, true).toBool());
  m_ticker.setInterval(kTickMs);
  connect(&m_ticker, &QTimer::timeout, this, [this] { m_session.tickAnimation(); });
  m_scrub.setSingleShot(true);
  m_scrub.setInterval(kScrubMs);
  connect(&m_scrub, &QTimer::timeout, this, [this] { m_session.seek(timeOfSlider(m_scrubTo)); });

  auto* column = new QVBoxLayout(this);
  column->setContentsMargins(0, 0, 0, 0);

  // the clips, each with the prop it moves
  auto* clips = new Section(tr("Clips"), QStringLiteral("animation.clips"));
  column->addWidget(clips);
  m_empty = new QLabel;
  m_empty->setWordWrap(true);
  clips->form()->addRow(m_empty);
  m_clips = new QListWidget;
  m_clips->setToolTip(
      tr("A model's clips and the DAZ animations on figures: click one to play it from its start; "
         "a DAZ animation's × takes it off its figure"));
  // a row is a line of text beside a tool button (a DAZ animation's ×)
  m_clips->setMaximumHeight(std::max(m_clips->fontMetrics().lineSpacing(), QToolButton().sizeHint().height()) * kClipRows
                            + 2 * m_clips->frameWidth());
  clips->form()->addRow(m_clips);
  connect(m_clips, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) { playRow(m_clips->row(item)); });
  connect(m_clips, &QListWidget::currentRowChanged, this, [this] { refresh(); });
  m_import = toolButton(tr("Import…"), tr("Play a DAZ animation (a .duf pose file with keys over time) on the selected figure; "
                                          "one made for another Genesis is fitted to it"));
  m_takeOff = toolButton(tr("Take off"), tr("Take the DAZ animation listed off its figure, back to the pose it had before; "
                                            "or stop the model's clip listed"));
  auto* clipTools = new QHBoxLayout;
  clipTools->setContentsMargins(0, 0, 0, 0);
  clipTools->addWidget(m_import);
  clipTools->addWidget(m_takeOff);
  clipTools->addStretch();
  clips->form()->addRow(clipTools);
  connect(m_import, &QToolButton::clicked, this, [this] { importAnimation(); });
  connect(m_takeOff, &QToolButton::clicked, this, [this] { takeOff(m_clips->currentRow()); });

  // the figure's gaits, made from its skeleton: a loop of each on the timeline, or walked by the keys
  auto* gaits = new Section(tr("Gaits"), QStringLiteral("animation.gaits"));
  column->addWidget(gaits);
  auto* gaitTools = new QHBoxLayout;
  gaitTools->setContentsMargins(0, 0, 0, 0);
  for(const daz::Gait gait : {daz::Gait::Idle, daz::Gait::Walk, daz::Gait::Run}) {
    const std::string_view label  = daz::gaitLabel(gait);
    QToolButton*           button = toolButton(
        QString::fromUtf8(label.data(), qsizetype(label.size())),
        tr("Put a loop of it on the figure, playing: made from the figure's own skeleton, a DAZ animation the timeline "
           "plays in place and a scene file keeps"));
    connect(button, &QToolButton::clicked, this, [this, gait] { m_session.putGait(figure(), gait); });
    gaitTools->addWidget(button);
    m_gaits.push_back(button);
  }
  gaitTools->addStretch();
  gaits->form()->addRow(gaitTools);
  m_walk = new QPushButton(tr("Walk with the keys"));
  m_walk->setCheckable(true);
  m_walk->setToolTip(
      tr("Walk the figure around the scene as a game's character: W A S D or the arrows to walk, Shift to run, drag "
         "to look around, Esc to stop. Where it went is one undo step. (View › Walk the figure, Ctrl+G)"));
  gaits->form()->addRow(m_walk);
  connect(m_walk, &QPushButton::clicked, this, [this] {
    if(m_walkByKeys)
      m_walkByKeys();
  });

  // the transport, the time, and how it plays
  auto* playback = new Section(tr("Playback"), QStringLiteral("animation.playback"));
  column->addWidget(playback);
  m_start = toolButton(QStringLiteral("|◀"), tr("To the start"));
  m_back  = toolButton(QStringLiteral("◀|"), tr("A frame back"));
  m_play  = new QPushButton;
  m_on    = toolButton(QStringLiteral("|▶"), tr("A frame on"));
  m_end   = toolButton(QStringLiteral("▶|"), tr("To the end"));
  m_rest = toolButton(tr("Rest pose"), tr("Stop, and back at rest: a DAZ animation's figure in the pose it had before it, "
                                          "a model in its own pose"));
  auto* transport = new QHBoxLayout;
  transport->setContentsMargins(0, 0, 0, 0);
  transport->addWidget(m_start);
  transport->addWidget(m_back);
  transport->addWidget(m_play, 1);
  transport->addWidget(m_on);
  transport->addWidget(m_end);
  transport->addWidget(m_rest);
  playback->form()->addRow(transport);
  connect(m_start, &QToolButton::clicked, this, [this] { m_session.seek(0.0f); });
  connect(m_back, &QToolButton::clicked, this, [this] { m_session.stepFrames(-1); });
  connect(m_on, &QToolButton::clicked, this, [this] { m_session.stepFrames(1); });
  connect(m_end, &QToolButton::clicked, this, [this] { m_session.seek(m_session.timelineEnd()); });
  connect(m_rest, &QToolButton::clicked, this, [this] { m_session.restPose(); });
  connect(m_play, &QPushButton::clicked, this, [this] {
    const bool play = !m_session.playback().playing;
    if(play)
      m_session.play();
    else
      m_session.pause();
    // the user's choice, which a scene opened follows
    QSettings().setValue(kPlayKey, play);
    m_session.setPlayOnOpen(play);
  });
  m_time = new QSlider(Qt::Horizontal);
  m_time->setToolTip(tr("The time shown, to the millisecond: drag to scrub. Paused, the view refines it to a still."));
  m_timeText = new QLabel;
  playback->form()->addRow(m_time);
  playback->form()->addRow(m_timeText);
  connect(m_time, &QSlider::valueChanged, this, [this](int value) {
    if(!m_time->isSliderDown() && value == sliderOf(m_session.playback().time))
      return;  // shown, not moved
    m_scrubTo = value;
    if(!m_scrub.isActive())
      m_scrub.start();
  });
  connect(m_time, &QSlider::sliderReleased, this, [this] {
    m_scrub.stop();
    m_session.seek(timeOfSlider(m_time->value()));
  });
  QStringList rates;
  for(const int fps : kFrameRates)
    rates << tr("%1 fps").arg(fps);
  m_controls.slider(
      playback->form(), tr("Speed"), tr("How fast it plays: times real time"), kSpeedRange,
      [this] { return double(m_session.playback().speed); },
      [this](double speed) {
        const auto& now = m_session.playback();
        m_session.setPlaybackOptions(float(speed), now.loop, now.fps);
      });
  m_controls.toggle(
      playback->form(), tr("Loop"), tr("At its end it starts again; off, it stops there"),
      [this] { return m_session.playback().loop; },
      [this](bool loop) {
        const auto& now = m_session.playback();
        m_session.setPlaybackOptions(now.speed, loop, now.fps);
      });
  m_controls.choice(
      playback->form(), tr("Frame rate"), tr("The frames a second a step goes by, and keys snap to"), rates,
      [this] {
        const auto at = std::ranges::find(kFrameRates, int(std::lround(m_session.playback().fps)));
        return at == std::end(kFrameRates) ? -1 : int(at - std::begin(kFrameRates));
      },
      [this](int choice) {
        const auto& now = m_session.playback();
        m_session.setPlaybackOptions(now.speed, now.loop, float(kFrameRates[size_t(choice)]));
      });
  m_controls.decimal(
      playback->form(), tr("Length"),
      tr("How long the timeline runs while keys move the scene, or nothing does: room to key past the last key. "
         "A clip or a DAZ animation runs its own length."),
      kLengthRange, [this] { return double(m_session.playback().length); },
      [this](double seconds) { m_session.setTimelineLength(float(seconds)); });
  auto* hint = new QLabel(tr("Pause on a frame and the view refines it to a still."));
  hint->setWordWrap(true);
  hint->setEnabled(false);  // drawn faint: a hint, not a control
  playback->form()->addRow(hint);

  // the selected prop's keys
  auto* keys = new Section(tr("Keys"), QStringLiteral("animation.keys"));
  column->addWidget(keys);
  m_keysOf = new QLabel;
  m_keysOf->setWordWrap(true);
  keys->form()->addRow(m_keysOf);
  m_strip         = new KeyStrip;
  m_strip->onSeek = [this](float time) { m_session.seek(time); };
  m_strip->onMove = [this](float from, float to) { m_session.moveKey(keyed(), from, to); };
  keys->form()->addRow(m_strip);
  m_key      = toolButton(tr("Key"), tr("Key the selected prop here: where it stands, and a figure's bones you posed"));
  m_unkey    = toolButton(tr("Delete"), tr("Take off the key picked on the strip, else the one here"));
  m_previous = toolButton(tr("◀ Key"), tr("To the key before"));
  m_next     = toolButton(tr("Key ▶"), tr("To the key after"));
  m_clear    = toolButton(tr("Clear"), tr("Take every key of the selected prop off"));
  auto* keyTools = new QHBoxLayout;
  keyTools->setContentsMargins(0, 0, 0, 0);
  for(QToolButton* button : {m_key, m_unkey, m_previous, m_next, m_clear})
    keyTools->addWidget(button);
  keyTools->addStretch();
  keys->form()->addRow(keyTools);
  m_autoKey = new QCheckBox(tr("Auto key"));
  m_autoKey->setToolTip(tr("An edit of a prop with keys keys what it changed at the time shown, as DAZ Studio does"));
  m_autoKey->setChecked(m_session.autoKey());
  keys->form()->addRow(m_autoKey);
  connect(m_key, &QToolButton::clicked, this, [this] { m_session.setKey(keyed()); });
  connect(m_unkey, &QToolButton::clicked, this, [this] {
    if(const auto key = keyHere())
      m_session.deleteKey(keyed(), *key);
  });
  connect(m_previous, &QToolButton::clicked, this, [this] {
    const doc::Prop* prop = m_session.document().scene->find(keyed());
    if(prop && prop->animation)
      if(const auto key = keyBefore(prop->animation->keys.times(), m_session.playback().time))
        m_session.seek(*key);
  });
  connect(m_next, &QToolButton::clicked, this, [this] {
    const doc::Prop* prop = m_session.document().scene->find(keyed());
    if(prop && prop->animation)
      if(const auto key = keyAfter(prop->animation->keys.times(), m_session.playback().time))
        m_session.seek(*key);
  });
  connect(m_clear, &QToolButton::clicked, this, [this] { m_session.clearKeys(keyed()); });
  connect(m_autoKey, &QCheckBox::toggled, this, [this](bool on) {
    QSettings().setValue(kAutoKeyKey, on);
    m_session.setAutoKey(on);
  });

  // its frames rendered
  auto* render = new Section(tr("Render"), QStringLiteral("animation.render"));
  column->addWidget(render);
  m_render = new QPushButton(tr("Save frames…"));
  m_render->setToolTip(
      tr("Render a range of the timeline's frames, each refined to its still, as numbered PNG, JPEG or "
         "EXR files (File › Save Animation Frames)"));
  render->form()->addRow(m_render);
  connect(m_render, &QPushButton::clicked, this, [this] {
    if(m_renderFrames)
      m_renderFrames();
  });
  column->addStretch();
  refresh();
}

AnimationPanel::~AnimationPanel() {
  // the run's playing, said as the window goes (the session is gone by now: only what was counted)
  if(m_forRun && m_runFrames > 0) {
    const double seconds = std::chrono::duration<double>(m_runLast - m_runSince).count();
    LOGI("Animation: %llu frames drawn in %.1f s while it played, %.1f a second\n",
         static_cast<unsigned long long>(m_runFrames), seconds, seconds > 0.0 ? double(m_runFrames) / seconds : 0.0);
  } else if(m_forRun)
    LOGW("Animation: no frame was drawn while it played\n");
}

uint32_t AnimationPanel::figure() {
  std::vector<FigureCandidate> figures;
  for(const doc::Prop& prop : m_session.document().scene->props)
    if(prop.figure && prop.shaping)
      figures.push_back({.id = prop.id, .character = prop.kindName == kCharacterKind});
  const uint32_t selected = m_session.selected();
  if(std::ranges::contains(figures, selected, &FigureCandidate::id))
    m_lastFigure = selected;
  return morphTarget(figures, selected, m_lastFigure);
}

uint32_t AnimationPanel::keyed() const {
  return m_session.document().scene->find(m_session.selected()) ? m_session.selected() : kNoFigure;
}

void AnimationPanel::refresh() {
  listClips();
  const doc::Scene& scene = *m_session.document().scene;
  const doc::Prop*  prop  = scene.find(keyed());
  m_keysOf->setText(prop ? tr("Keys of %1").arg(QString::fromStdString(prop->name)) :
                           tr("Select a prop to key it: where it stands, and a figure's pose."));
  const bool hasKeys = prop && prop->animation && !prop->animation->keys.empty();
  m_key->setEnabled(prop != nullptr);
  m_unkey->setEnabled(hasKeys);
  m_previous->setEnabled(hasKeys);
  m_next->setEnabled(hasKeys);
  m_clear->setEnabled(hasKeys);
  const bool figured = figure() != kNoFigure;
  m_import->setEnabled(figured);
  for(QToolButton* gait : m_gaits)
    gait->setEnabled(figured);
  m_walk->setEnabled(figured || m_session.walking() != 0);
  {
    const QSignalBlocker quiet(m_walk);
    m_walk->setChecked(m_session.walking() != 0);
  }
  const int row = m_clips->currentRow();
  m_takeOff->setEnabled(row >= 0 && size_t(row) < m_rows.size());
  if(row >= 0 && size_t(row) < m_rows.size())
    m_takeOff->setText(m_rows[size_t(row)].clip == kFigureClip ? tr("Take off") : tr("Stop clip"));
  showTime();
}

void AnimationPanel::listClips() {
  const doc::Scene& scene = *m_session.document().scene;
  std::vector<Row>  rows;
  QStringList       labels;
  std::vector<bool> playing;
  size_t            owners = 0;
  for(const doc::Prop& prop : scene.props) {
    const bool has = (prop.model && !prop.model->clips.empty()) || (prop.animation && prop.animation->figure);
    owners += has ? 1 : 0;
  }
  for(const doc::Prop& prop : scene.props) {
    const QString owner = owners > 1 ? QStringLiteral(" · %1").arg(QString::fromStdString(prop.name)) : QString();
    if(prop.model) {
      const scene::Clip* plays = doc::playingClip(prop);
      for(size_t c = 0; c < prop.model->clips.size(); ++c) {
        const scene::Clip& clip = prop.model->clips[c];
        rows.push_back({.prop = prop.id, .clip = int32_t(c)});
        QString label = tr("%1%2 · %3 s").arg(QString::fromStdString(clip.name), owner).arg(double(clip.duration()), 0, 'f', 2);
        if(clip.channels.empty())
          label += clip.unplayed > 0 ? tr(" (morph weights, not played yet)") : tr(" (moves nothing)");
        labels << label;
        playing.push_back(plays == &clip);
      }
    }
    if(prop.animation && prop.animation->figure) {
      // one a scene file named: once read, its length; a VaM clip the old app played, kept as it came
      const doc::FigureAnimation& animation = *prop.animation->figure;
      rows.push_back({.prop = prop.id, .clip = kFigureClip});
      QString label = QString::fromStdString(animation.name) + owner;
      if(animation.vam)
        label += tr(" (a VaM clip: not played here)");
      else if(!prop.figure)
        label += tr(" (read once its figure is)");
      else if(m_session.readingAnimation(prop.id))
        label += tr(" (reading…)");
      else if(!animation.clip)
        label += tr(" (not found)");
      else {
        label += tr(" · %1 s").arg(double(animation.duration), 0, 'f', 2);
        if(!animation.clip->madeFor.empty())
          label += tr(" (from %1)").arg(QString::fromStdString(animation.clip->madeFor));
      }
      labels << label;
      playing.push_back(animation.clip != nullptr);
    }
  }
  // listed again only when what it lists changed, so a click's row stays
  std::string listed;
  for(size_t i = 0; i < rows.size(); ++i)
    listed += std::format("{}|{}|{}|{}\n", rows[i].prop, rows[i].clip, labels[qsizetype(i)].toStdString(), playing[i] ? 1 : 0);
  if(listed == m_listed)
    return;
  m_listed       = std::move(listed);
  const int keep = m_clips->currentRow();
  m_rows         = std::move(rows);
  const QSignalBlocker quiet(m_clips);
  m_clips->clear();
  for(qsizetype i = 0; i < labels.size(); ++i) {
    // a row: its name (a click on it plays it, the list's), and a DAZ animation's × (the old app's), which
    // takes it off without playing it
    auto* row    = new QWidget;
    auto* line   = new QHBoxLayout(row);
    auto* text   = new QLabel((playing[size_t(i)] ? QStringLiteral("▶ ") : QStringLiteral("    ")) + labels[i]);
    QFont strong = text->font();
    strong.setBold(playing[size_t(i)]);
    text->setFont(strong);
    text->setAttribute(Qt::WA_TransparentForMouseEvents);  // the list's click
    line->setContentsMargins(0, 0, 0, 0);
    line->addWidget(text, 1);
    if(const Row of = m_rows[size_t(i)]; of.clip == kFigureClip) {
      QToolButton* off =
          toolButton(QStringLiteral("×"), tr("Take this animation off the figure, back to the pose it had before"));
      // after the click: taken off, the list is made again, this button with it
      connect(off, &QToolButton::clicked, this, [this, of] { m_session.removeAnimation(of.prop); }, Qt::QueuedConnection);
      line->addWidget(off);
    }
    auto* item = new QListWidgetItem;
    item->setSizeHint(row->sizeHint());
    m_clips->addItem(item);
    m_clips->setItemWidget(item, row);
  }
  m_clips->setCurrentRow(keep < m_clips->count() ? keep : -1);
  m_clips->setVisible(!m_rows.empty());
  m_empty->setVisible(m_rows.empty());
  m_empty->setText(
      tr("Nothing in the scene has animations. Import a DAZ animation onto a figure, open one from the "
         "Library's Poses with the figure selected, or key a prop below."));
}

void AnimationPanel::showTime() {
  const session::Session::Playback& playback = m_session.playback();
  const float                       end      = m_session.timelineEnd();
  const bool                        moves    = m_session.animated();
  m_play->setText(playback.playing ? tr("Pause") : tr("Play"));
  m_play->setEnabled(moves || playback.playing);
  for(QToolButton* button : {m_start, m_back, m_on, m_end})
    button->setEnabled(end > 0.0f);
  m_rest->setEnabled(moves);
  m_render->setEnabled(moves);
  if(!m_time->isSliderDown()) {
    // to the millisecond; its arrows a frame, Page Up and Down a second
    const QSignalBlocker quiet(m_time);
    m_time->setRange(0, sliderOf(end));
    m_time->setSingleStep(std::max(1, sliderOf(1.0f / playback.fps)));
    m_time->setPageStep(kSliderPerSecond);
    m_time->setValue(sliderOf(playback.time));
  }
  m_timeText->setText(playback.shown ? tr("%1 of %2 s").arg(timeText(playback.time, playback.fps)).arg(double(end), 0, 'f', 2) :
                                       tr("At rest"));
  const doc::Prop* prop = m_session.document().scene->find(keyed());
  m_strip->show(prop && prop->animation ? prop->animation->keys.times() : std::vector<float>{}, playback.time, end,
                playback.fps);
  m_controls.refresh();
  // the timeline moved on while it plays; still, it rests
  if(playback.playing && !m_ticker.isActive())
    m_ticker.start();
  else if(!playback.playing && m_ticker.isActive())
    m_ticker.stop();
  // a run's frames, counted as they are drawn while it plays
  if(m_forRun && playback.playing) {
    const uint64_t drawn = m_session.sceneInfo().drawn;
    const auto     now   = std::chrono::steady_clock::now();
    if(!m_runDrawn) {
      m_runDrawn = drawn;
      m_runSince = now;
    } else if(drawn > *m_runDrawn) {
      m_runFrames += drawn - *m_runDrawn;
      m_runDrawn = drawn;
      m_runLast  = now;
    }
  }
}

void AnimationPanel::playRow(int row) {
  if(row < 0 || size_t(row) >= m_rows.size())
    return;
  const Row picked = m_rows[size_t(row)];
  if(picked.clip != kFigureClip)
    m_session.setClip(picked.prop, picked.clip);
  m_session.seek(0.0f);
  m_session.play();
}

void AnimationPanel::takeOff(int row) {
  if(row < 0 || size_t(row) >= m_rows.size())
    return;
  const Row picked = m_rows[size_t(row)];
  if(picked.clip == kFigureClip)
    m_session.removeAnimation(picked.prop);
  else
    m_session.setClip(picked.prop, doc::kNoClip);
}

void AnimationPanel::importAnimation() {
  const uint32_t on = figure();
  if(on == kNoFigure)
    return;
  const std::vector<std::filesystem::path> library = contentLibrary();
  const QString start = library.empty() ? QString() : QString::fromStdWString((library.front() / kPeopleFolder).wstring());
  const QString chosen =
      QFileDialog::getOpenFileName(this, tr("Import a DAZ animation"), start, tr("DAZ pose file with keys (*.duf)"));
  if(chosen.isEmpty())
    return;
  // in a folder of the content library, else in a content folder of its own (one holding a data folder)
  // above it, as the old app found it
  const auto place = daz::Library(library).placeOf(std::filesystem::path(chosen.toStdWString()));
  if(!place) {
    notify(*window(),
           tr("%1 isn't in a DAZ content library: no folder above it holds a data folder").arg(QDir::toNativeSeparators(chosen)),
           NoticeKind::Error);
    return;
  }
  m_session.openAnimation(on, place->path, place->ours ? std::filesystem::path() : place->root);
}

std::optional<float> AnimationPanel::keyHere() const {
  if(m_strip->picked())
    return m_strip->picked();
  const doc::Prop* prop = m_session.document().scene->find(keyed());
  if(!prop || !prop->animation)
    return std::nullopt;
  const auto& playback = m_session.playback();
  return keyNear(prop->animation->keys.times(), playback.time, onKeyWithin(playback.fps));
}

void AnimationPanel::putAnimationWhenDrawn(const QString& file) {
  auto* timer = new QTimer(this);
  connect(timer, &QTimer::timeout, this, [this, timer, file = file.toStdString()] {
    const session::Session::SceneInfo& scene = m_session.sceneInfo();
    if(scene.loading || scene.triangles == 0)
      return;  // the scene is still on its way
    timer->stop();
    timer->deleteLater();
    const uint32_t on = figure();
    if(on == kNoFigure) {
      LOGE("Animation: the scene has no DAZ figure to put %s on\n", file.c_str());
      return;
    }
    m_session.setSelected(on);
    m_session.openAnimation(on, file);
  });
  timer->start(kWhenDrawnMs);
}

void AnimationPanel::playForRun() {
  m_forRun = true;
  m_session.setPlayOnOpen(true);
}

}  // namespace fv::app
