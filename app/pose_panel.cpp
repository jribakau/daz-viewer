#include "app/pose_panel.hpp"

#include "app/folders.hpp"
#include "engine/daz/editable.hpp"
#include "engine/daz/library.hpp"
#include "engine/session/session.hpp"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QSettings>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <format>
#include <initializer_list>
#include <span>
#include <utility>

namespace fv::app {

namespace {
// How long values set wait for the others of the same frame before they are sent, ms: a drag's mouse
// moves come far faster than a figure is reposed and drawn (the Morphs tab's)
constexpr int kSendIntervalMs = 16;
// The list's height at the least, px: a group's worth of bones without scrolling the panel
constexpr int kListMinHeight = 260;
// The gizmo's snap steps' boxes (the old app's GizmoOptions): a turn's, degrees, in tenths; a move's,
// metres, in millimetres, its arrows stepping it a centimetre
constexpr double kLeastTurnStep  = 0.5;
constexpr double kMostTurnStep   = 180.0;
constexpr int    kTurnStepPlaces = 1;
constexpr double kLeastMoveStep  = 0.001;
constexpr double kMostMoveStep   = 10.0;
constexpr double kMoveStepStep   = 0.01;
constexpr int    kMoveStepPlaces = 3;
// what the settings keep the gizmo's choices under
constexpr char kWorldKey[]    = "pose/world";
constexpr char kSnapKey[]     = "pose/snap";
constexpr char kTurnStepKey[] = "pose/snapRotate";
constexpr char kMoveStepKey[] = "pose/snapMove";
// what a scene file calls a body, which the tab goes to by itself among other figures (the Morphs tab's)
constexpr std::string_view kCharacterKind = "character";
constexpr uint32_t         kNoProp        = 0;
// the library folder Load… opens in, as the old app's did
constexpr char kPeopleFolder[] = "People";

QToolButton* toolButton(const QString& text, const QString& tip) {
  auto* button = new QToolButton;
  button->setText(text);
  button->setToolTip(tip);
  button->setAutoRaise(true);
  return button;
}
}  // namespace

PosePanel::PosePanel(session::Session& session)
    : m_session(session) {
  m_sendTimer.setSingleShot(true);
  connect(&m_sendTimer, &QTimer::timeout, this, [this] { send(); });

  // which figure it edits, once the scene has more than one it could be
  m_targetRow = new QWidget;
  m_target    = new QComboBox;
  m_target->setToolTip(tr("Which figure the pose is for: pose another one"));
  auto* targetLine = new QHBoxLayout(m_targetRow);
  targetLine->setContentsMargins(0, 0, 0, 0);
  targetLine->addWidget(new QLabel(tr("Editing")));
  targetLine->addWidget(m_target, 1);
  connect(m_target, &QComboBox::activated, this, [this](int index) {
    if(index >= 0 && size_t(index) < m_targets.size())
      m_session.setSelected(m_targets[size_t(index)]);
  });

  m_empty = new QLabel(tr("No posable figure selected.\nSelect a DAZ figure in the Scene tab or the viewport."));
  m_empty->setAlignment(Qt::AlignCenter);
  m_empty->setWordWrap(true);

  // the search, Posed only (kept while the app runs, as the old app's), and the tools
  m_search = new QLineEdit;
  m_search->setPlaceholderText(tr("Search bones"));
  m_search->setClearButtonEnabled(true);
  m_onlyPosed = toolButton(tr("Posed only"), tr("List only the bones posed away from how the figure loaded"));
  m_onlyPosed->setCheckable(true);
  m_load   = toolButton(tr("Load…"), tr("Apply a DAZ pose preset (.duf) to this figure"));
  m_mirror = toolButton(tr("Mirror"), tr("Swap the left and right sides of the pose, or pose one side as the other"));
  m_mirror->setPopupMode(QToolButton::MenuButtonPopup);
  auto* mirrorMenu = new QMenu(m_mirror);
  m_mirror->setMenu(mirrorMenu);
  m_reset = toolButton(tr("Reset"), tr("Back to the pose the figure loaded with (Ctrl+Z brings this one back)"));
  m_default = toolButton(tr("Default pose"),
                         tr("Every bone straight, as DAZ's Zero Figure Pose: the figure's default pose, where it "
                            "stands (Ctrl+Z brings the pose back). Reset goes back to the pose it loaded with instead."));
  m_eyes          = toolButton(tr("Eyes on camera"), tr("Turn the eyes so they look at the camera"));
  m_copy          = toolButton(tr("Copy"), tr("Copy the pose, to paste onto this figure later or onto another"));
  m_paste         = toolButton(tr("Paste"), tr("Pose the figure as the pose copied: its bones of the same names"));
  auto* searchRow = new QHBoxLayout;
  searchRow->setContentsMargins(0, 0, 0, 0);
  searchRow->addWidget(m_search, 1);
  searchRow->addWidget(m_onlyPosed);
  auto* tools = new QHBoxLayout;
  tools->setContentsMargins(0, 0, 0, 0);
  for(QToolButton* button : {m_load, m_mirror, m_reset, m_copy, m_paste})
    tools->addWidget(button);
  tools->addStretch();
  auto* moreTools = new QHBoxLayout;
  moreTools->setContentsMargins(0, 0, 0, 0);
  moreTools->addWidget(m_default);
  moreTools->addWidget(m_eyes);
  moreTools->addStretch();

  // the gizmo's choices: its axes (X) and its snapping (Shift+X), with their steps
  const QSettings saved;
  m_world = new QAction(tr("World axes"), this);
  m_world->setCheckable(true);
  m_world->setChecked(saved.value(kWorldKey, false).toBool());
  m_world->setShortcut(QKeySequence(Qt::Key_X));
  m_world->setToolTip(tr("The gizmo's rings along the world's axes (X); off, along the bone's own joint, each ring one of its sliders"));
  m_snap = new QAction(tr("Snap"), this);
  m_snap->setCheckable(true);
  m_snap->setChecked(saved.value(kSnapKey, false).toBool());
  m_snap->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_X));
  m_snap->setToolTip(tr("A drag of the gizmo goes in whole steps from where it started (Shift+X)"));
  addAction(m_world);
  addAction(m_snap);
  auto* worldButton = new QToolButton;
  worldButton->setDefaultAction(m_world);
  worldButton->setAutoRaise(true);
  auto* snapButton = new QToolButton;
  snapButton->setDefaultAction(m_snap);
  snapButton->setAutoRaise(true);
  m_turnStep = new QDoubleSpinBox;
  m_turnStep->setRange(kLeastTurnStep, kMostTurnStep);
  m_turnStep->setSuffix(QStringLiteral("°"));
  m_turnStep->setDecimals(kTurnStepPlaces);
  m_turnStep->setToolTip(tr("A snapped turn's step"));
  m_turnStep->setValue(saved.value(kTurnStepKey, double(session::GizmoOptions{}.rotateStep)).toDouble());
  m_moveStep = new QDoubleSpinBox;
  m_moveStep->setRange(kLeastMoveStep, kMostMoveStep);
  m_moveStep->setDecimals(kMoveStepPlaces);
  m_moveStep->setSingleStep(kMoveStepStep);
  m_moveStep->setSuffix(tr(" m"));
  m_moveStep->setToolTip(tr("A snapped move's step"));
  m_moveStep->setValue(saved.value(kMoveStepKey, double(session::GizmoOptions{}.moveStep)).toDouble());
  auto* gizmoRow = new QHBoxLayout;
  gizmoRow->setContentsMargins(0, 0, 0, 0);
  gizmoRow->addWidget(new QLabel(tr("Gizmo")));
  gizmoRow->addWidget(worldButton);
  gizmoRow->addWidget(snapButton);
  gizmoRow->addWidget(m_turnStep);
  gizmoRow->addWidget(m_moveStep);
  gizmoRow->addStretch();
  auto* hint = new QLabel(tr("Click the body to pick a bone, drag the rings to turn it"));
  hint->setWordWrap(true);
  hint->setEnabled(false);  // drawn faint: a hint, not a control

  // the bones, each with its sliders
  m_list = new PoseBoneList(
      {.value = [this](uint32_t bone, size_t axis) { return valueOf(bone, axis); },
       .posed =
           [this](uint32_t bone) {
             // as its sliders show it: with the value waiting
             if(m_pending && m_pending->bone == bone && isChannel(bone, 0)) {
               const std::vector<daz::PoseAxis>& axes = rig()->bones[bone].axes;
               for(size_t a = 0; a < axes.size(); ++a)
                 if(valueOf(bone, a) != axes[a].initial)
                   return true;
               return false;
             }
             return m_reading && m_listedFigure == m_figure && bone < rig()->bones.size() && m_reading->posed(bone);
           },
       .pick =
           [this](uint32_t bone) {
             if(m_prop != kNoProp && m_listedFigure == m_figure)
               m_session.selectBone(m_prop, bone);
           },
       .reset =
           [this](uint32_t bone) {
             flush();
             if(const daz::ShapeValues* now = values(); now && m_listedFigure == m_figure && bone < rig()->bones.size())
               apply(daz::boneResetChanges(*now, rig()->bones[bone]), std::format("Reset {}", rig()->bones[bone].label));
           },
       .press   = [this](uint32_t bone, size_t axis) { press(bone, axis); },
       .set     = [this](uint32_t bone, size_t axis, double value, PoseSetting how) { set(bone, axis, value, how); },
       .release = [this](uint32_t bone, size_t axis) { release(bone, axis); }});
  m_list->setMinimumHeight(kListMinHeight);

  m_controls   = new QWidget;
  auto* column = new QVBoxLayout(m_controls);
  column->setContentsMargins(0, 0, 0, 0);
  column->addLayout(searchRow);
  column->addLayout(tools);
  column->addLayout(moreTools);
  column->addLayout(gizmoRow);
  column->addWidget(hint);
  column->addWidget(m_list, 1);
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(m_targetRow);
  layout->addWidget(m_empty);
  layout->addWidget(m_controls, 1);

  // what each control does
  connect(m_search, &QLineEdit::textChanged, this, [this] { refresh(); });
  connect(m_onlyPosed, &QToolButton::toggled, this, [this] { refresh(); });
  connect(m_load, &QToolButton::clicked, this, [this] { loadPreset(); });
  connect(m_mirror, &QToolButton::clicked, this, [this] { mirror(Mirroring::Swap); });
  mirrorMenu->addAction(tr("Mirror the pose"), this, [this] { mirror(Mirroring::Swap); })->setToolTip(tr("Swap the left and right sides of the pose"));
  mirrorMenu->addAction(tr("Pose the right as the left"), this, [this] { mirror(Mirroring::RightAsLeft); })
      ->setToolTip(tr("Each right bone takes its left counterpart's pose, mirrored"));
  mirrorMenu->addAction(tr("Pose the left as the right"), this, [this] { mirror(Mirroring::LeftAsRight); })
      ->setToolTip(tr("Each left bone takes its right counterpart's pose, mirrored"));
  mirrorMenu->setToolTipsVisible(true);
  // each tool reads the pose once what waits has gone, so it works on what the sliders show
  connect(m_reset, &QToolButton::clicked, this, [this] {
    flush();
    if(const daz::ShapeValues* now = values())
      apply(daz::resetChanges(*now, *rig()), "Reset pose");
  });
  connect(m_default, &QToolButton::clicked, this, [this] {
    flush();
    if(const daz::ShapeValues* now = values())
      apply(daz::defaultPoseChanges(*now, *rig()), "Default pose");
  });
  connect(m_eyes, &QToolButton::clicked, this, [this] {
    flush();
    m_session.aimEyes(m_prop);
  });
  connect(m_copy, &QToolButton::clicked, this, [this] {
    flush();
    if(const daz::ShapeValues* now = values())
      QApplication::clipboard()->setText(poseText(daz::copiedPose(*now, *rig())));
  });
  connect(m_paste, &QToolButton::clicked, this, [this] {
    if(const auto pose = poseFromText(QApplication::clipboard()->text()))
      apply(*pose, "Paste pose");
  });
  // whether the clipboard holds a pose, read once it changes (and the tab shows), not at every edit: a
  // read of it can wait on the app that owns it
  connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
    m_canPaste.reset();
    if(m_shown)
      showValues();
  });
  for(QAction* choice : {m_world, m_snap})
    connect(choice, &QAction::toggled, this, [this] { takeGizmoOptions(); });
  connect(m_turnStep, &QDoubleSpinBox::valueChanged, this, [this] { takeGizmoOptions(); });
  connect(m_moveStep, &QDoubleSpinBox::valueChanged, this, [this] { takeGizmoOptions(); });
  takeGizmoOptions();
  refresh();
}

void PosePanel::takeGizmoOptions() {
  QSettings saved;
  saved.setValue(kWorldKey, m_world->isChecked());
  saved.setValue(kSnapKey, m_snap->isChecked());
  saved.setValue(kTurnStepKey, m_turnStep->value());
  saved.setValue(kMoveStepKey, m_moveStep->value());
  m_session.setGizmoOptions({.world      = m_world->isChecked(),
                             .snap       = m_snap->isChecked(),
                             .rotateStep = float(m_turnStep->value()),
                             .moveStep   = float(m_moveStep->value())});
}

void PosePanel::setShown(bool shown) {
  if(!shown)
    flush();  // what waits isn't lost to a tab changed
  m_shown = shown;
  m_session.setPosing(shown);
  if(shown)
    refresh();  // what it hasn't read while hidden
}

const daz::ShapeValues* PosePanel::values() const {
  const doc::Prop* prop = m_prop != kNoProp ? m_session.document().scene->find(m_prop) : nullptr;
  return prop && prop->figure == m_figure && prop->shaping ? prop->shaping.get() : nullptr;
}

const daz::PoseRig* PosePanel::rig() const {
  return m_figure ? &m_figure->poseRig() : nullptr;
}

bool PosePanel::isChannel(uint32_t bone, size_t axis) const {
  return rig() && bone < rig()->bones.size() && axis < rig()->bones[bone].axes.size();
}

float PosePanel::valueOf(uint32_t bone, size_t axis) const {
  if(m_listedFigure != m_figure || !isChannel(bone, axis))
    return 0.0f;  // a row of another figure's, about to go
  if(m_pending && m_pending->bone == bone && m_pending->axis == axis)
    return m_pending->value;
  return m_reading ? m_reading->value(bone, axis) : rig()->bones[bone].axes[axis].initial;
}

void PosePanel::refresh() {
  takeFigure();
  if(!m_shown)
    return;  // read once it shows: what it shows is only read while it does
  readPose();
  showList();
  showValues();
}

void PosePanel::takeFigure() {
  uint32_t target = kNoProp;
  {
    // read before anything is sent: a send makes another version of the document, and may let this one go
    const doc::Scene&     scene = *m_session.document().scene;
    std::vector<uint32_t> figures, characters;
    for(const doc::Prop& prop : scene.props)
      if(prop.figure && prop.shaping) {
        figures.push_back(prop.id);
        if(prop.kindName == kCharacterKind)
          characters.push_back(prop.id);
      }
    // the one selected, else the last selected, else the only character or the only figure (morphTarget's)
    const uint32_t selected = m_session.selected();
    if(std::ranges::contains(figures, selected))
      m_lastFigure = selected;
    for(const uint32_t chosen : {selected, m_lastFigure})
      if(target == kNoProp && chosen != kNoProp && std::ranges::contains(figures, chosen))
        target = chosen;
    if(target == kNoProp)
      target = characters.size() == 1 ? characters.front() : figures.size() == 1 ? figures.front() : kNoProp;

    if(figures != m_targets) {
      m_targets = figures;
      const QSignalBlocker quiet(m_target);
      m_target->clear();
      for(const uint32_t id : m_targets)
        m_target->addItem(QString::fromStdString(scene.find(id)->name));
    }
    const QSignalBlocker quiet(m_target);
    const auto           at = std::ranges::find(m_targets, target);
    m_target->setCurrentIndex(at == m_targets.end() ? -1 : int(at - m_targets.begin()));
    m_target->setPlaceholderText(tr("Choose…"));
  }
  m_targetRow->setVisible(m_targets.size() > 1);

  // what was set goes to the figure it was set on, before another is taken
  if(target != m_prop)
    flush();
  // the document's version as it is now, the send's if one was made
  const doc::Prop* prop = m_session.document().scene->find(target);
  m_prop                = prop ? prop->id : kNoProp;
  if(!prop || prop->figure != m_figure)
    m_pending.reset();  // a channel of the figure it was, which this one numbers otherwise
  m_figure = prop ? prop->figure : nullptr;
  m_empty->setVisible(!m_figure);
  m_controls->setVisible(m_figure != nullptr);
}

void PosePanel::readPose() {
  const doc::Prop*                        prop = m_prop != kNoProp ? m_session.document().scene->find(m_prop) : nullptr;
  std::shared_ptr<const daz::ShapeValues> now  = prop && m_figure && prop->figure == m_figure ? prop->shaping : nullptr;
  if(now == m_readValues && m_figure == m_readFigure)
    return;  // the same values of the same figure: read already
  m_readValues = now;
  m_readFigure = m_figure;
  if(!now) {
    m_reading.reset();
    m_canStraighten = m_hasEyes = false;
    return;
  }
  m_reading.emplace(*now, *rig());
  m_canStraighten = !daz::defaultPoseChanges(*now, *rig()).empty();
  m_hasEyes       = std::ranges::any_of(rig()->bones, [](const daz::PoseBone& bone) {
    return daz::isEyeBone(bone.name) && bone.find(daz::Motion::Rotation, 0);
  });
}

void PosePanel::showList() {
  if(!m_reading) {
    if(m_listedFigure || !m_listed.empty()) {
      m_listed.clear();
      m_listedFigure.reset();
      m_list->setList(nullptr, {}, false);
    }
    return;
  }
  // not under the pointer: a bone Posed only drops as its slider is dragged back stays until it is let go
  if(m_list->held() && m_figure == m_listedFigure)
    return;
  const std::string          filter   = m_search->text().trimmed().toStdString();
  const bool                 narrowed = !filter.empty() || m_onlyPosed->isChecked();
  std::vector<PoseListGroup> listed   = poseList(*rig(), *m_reading, filter, m_onlyPosed->isChecked());
  if(listed == m_listed && m_figure == m_listedFigure && narrowed == m_narrowed)
    return;
  m_listed       = std::move(listed);
  m_listedFigure = m_figure;
  m_narrowed     = narrowed;
  m_list->setList(std::shared_ptr<const daz::PoseRig>(m_figure, &m_figure->poseRig()), m_listed, narrowed);
}

void PosePanel::showValues() {
  const bool any = m_reading && m_reading->posedCount() > 0;
  m_onlyPosed->setText(m_reading ? tr("Posed only (%1)").arg(m_reading->posedCount()) : tr("Posed only"));
  m_mirror->setEnabled(any);
  m_reset->setEnabled(any);
  m_default->setEnabled(m_reading && m_canStraighten);
  m_eyes->setEnabled(m_reading && m_hasEyes);
  m_copy->setEnabled(m_reading.has_value());
  if(!m_canPaste)
    m_canPaste = poseFromText(QApplication::clipboard()->text()).has_value();
  m_paste->setEnabled(m_reading && *m_canPaste);
  const std::optional<uint32_t> picked = m_reading && m_session.selected() == m_prop ? m_session.selectedBone() : std::nullopt;
  m_list->showValues(picked);
}

void PosePanel::set(uint32_t bone, size_t axis, double value, PoseSetting how) {
  if(m_listedFigure != m_figure || !values() || !isChannel(bone, axis))
    return;
  // what waits of another gesture, or another channel, goes first: an undo step of its own
  const bool keys = how == PoseSetting::Step;
  if(m_pending && (how == PoseSetting::Typed || keys != m_pendingKeys || m_pending->bone != bone || m_pending->axis != axis))
    flush();
  if(how == PoseSetting::Typed)
    ++m_gesture;
  m_pendingKeys = keys;
  m_pending     = Waiting{.bone = bone, .axis = axis, .value = rig()->bones[bone].axes[axis].held(float(value))};
  if(how == PoseSetting::Typed)
    flush();
  else if(!m_sendTimer.isActive())
    m_sendTimer.start(kSendIntervalMs);
  showValues();
}

void PosePanel::press(uint32_t bone, size_t axis) {
  if(m_listedFigure != m_figure || !isChannel(bone, axis))
    return;
  // a gesture of its own, which sends nothing until the slider moves: a press alone leaves the value as
  // it is, off the slider's steps or past its ends as it may be
  flush();
  ++m_gesture;
  m_pendingKeys = false;
}

void PosePanel::release(uint32_t bone, size_t axis) {
  if(m_pending && !m_pendingKeys && m_pending->bone == bone && m_pending->axis == axis)
    flush();
  refresh();  // the list as it is now: it isn't listed again while a slider is held
}

void PosePanel::flush() {
  m_sendTimer.stop();
  send();
}

void PosePanel::send() {
  if(!m_pending)
    return;
  const Waiting waiting = *std::exchange(m_pending, std::nullopt);
  if(!values() || !isChannel(waiting.bone, waiting.axis))
    return;
  const daz::PoseBone& bone = rig()->bones[waiting.bone];
  const daz::PoseAxis& axis = bone.axes[waiting.axis];
  const daz::PoseValue change{.bone = bone.id, .motion = axis.motion, .axis = axis.axis, .value = waiting.value};
  const size_t         slot = daz::channelSlot(axis.motion, axis.axis);
  // a gesture of one channel (a drag, however long it pauses; a value typed) is one step, a run of key
  // steps in quick succession another
  using Merge             = doc::History::Merge;
  const std::string kind  = m_pendingKeys ? std::format("pose {} {} {} keys", m_prop, bone.id, slot) :
                                            std::format("pose {} {} {} #{}", m_prop, bone.id, slot, m_gesture);
  const std::string label = std::format("Set {} {}", bone.label, poseAxisName(axis).toStdString());
  m_session.setPose(m_prop, std::span(&change, 1), label, kind, m_pendingKeys ? Merge::Window : Merge::Gesture);
}

void PosePanel::apply(const std::vector<daz::PoseValue>& changes, const std::string& label) {
  flush();
  if(!changes.empty())
    m_session.setPose(m_prop, changes, label);
}

void PosePanel::mirror(Mirroring how) {
  flush();
  const daz::ShapeValues* now = values();
  if(!now)
    return;
  switch(how) {
    case Mirroring::Swap:
      apply(daz::mirrorChanges(*now, *rig()), "Mirror pose");
      break;
    case Mirroring::RightAsLeft:
      apply(daz::symmetryChanges(*now, *rig(), true), "Pose the right as the left");
      break;
    case Mirroring::LeftAsRight:
      apply(daz::symmetryChanges(*now, *rig(), false), "Pose the left as the right");
      break;
  }
}

void PosePanel::loadPreset() {
  const std::vector<std::filesystem::path> library = contentLibrary();
  const QString start = library.empty() ? QString() : QString::fromStdWString((library.front() / kPeopleFolder).wstring());
  const QString chosen = QFileDialog::getOpenFileName(this, tr("Open a DAZ pose preset"), start, tr("DAZ pose preset (*.duf)"));
  if(chosen.isEmpty())
    return;
  // in a folder of the content library, else in a content folder of its own (one holding a data folder)
  // above it, as the old app found it
  const auto place = daz::Library(library).placeOf(std::filesystem::path(chosen.toStdWString()));
  if(!place) {
    QMessageBox::warning(
        this, tr("Load pose"),
        tr("%1 isn't in a DAZ content library: no folder above it holds a data folder").arg(QDir::toNativeSeparators(chosen)));
    return;
  }
  flush();  // what waits goes first
  m_session.applyPosePreset(m_prop, place->path, place->ours ? std::filesystem::path() : place->root);
}

}  // namespace fv::app
