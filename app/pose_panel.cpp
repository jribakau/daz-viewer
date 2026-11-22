#include "app/pose_panel.hpp"

#include "app/folders.hpp"
#include "engine/daz/editable.hpp"
#include "engine/session/session.hpp"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <initializer_list>

namespace fv::app {

namespace {
// How long values set wait for the others of the same frame before they are sent, ms: a drag's mouse
// moves come far faster than a figure is reposed and drawn (the Morphs tab's)
constexpr int kSendIntervalMs = 16;
// The tree's height at the least, px: a group's worth of bones without scrolling the panel
constexpr int kTreeMinHeight = 260;
// The gizmo's snap steps' boxes: a turn's, degrees, and a move's, metres (the old app's GizmoOptions)
constexpr double kLeastTurnStep  = 0.5;
constexpr double kMostTurnStep   = 180.0;
constexpr double kLeastMoveStep  = 0.001;
constexpr double kMostMoveStep   = 10.0;
constexpr int    kMoveStepPlaces = 3;
// what the settings keep the gizmo's choices, the Posed only switch and the groups opened under
constexpr char kWorldKey[]     = "pose/world";
constexpr char kSnapKey[]      = "pose/snap";
constexpr char kTurnStepKey[]  = "pose/snapRotate";
constexpr char kMoveStepKey[]  = "pose/snapMove";
constexpr char kOnlyPosedKey[] = "pose/onlyPosed";
constexpr char kGroupOpenKey[] = "pose/open/";
// what a scene file calls a body, which the tab goes to by itself among other figures (the Morphs tab's)
constexpr std::string_view kCharacterKind = "character";
// a tree item's bone, by its place in daz::PoseRig::bones; a group's has none
constexpr int      kBoneRole = Qt::UserRole;
constexpr int      kNoBone   = -1;
constexpr uint32_t kNoProp   = 0;
// the library folder Load… opens in, as the old app's did
constexpr char kPeopleFolder[] = "People";

// Runs `handle` for each event the object it watches gets; true from it takes the event
class EventHook final : public QObject {
public:
  EventHook(QObject* parent, std::function<bool(QEvent*)> handle)
      : QObject(parent)
      , m_handle(std::move(handle)) {}
  bool eventFilter(QObject* /*watched*/, QEvent* event) override { return m_handle(event); }

private:
  std::function<bool(QEvent*)> m_handle;
};

QToolButton* toolButton(const QString& text, const QString& tip) {
  auto* button = new QToolButton;
  button->setText(text);
  button->setToolTip(tip);
  button->setAutoRaise(true);
  return button;
}

// The library path of `file` (absolute), in one of the content library's folders; empty for one in none
std::string libraryPathOf(const std::filesystem::path& file) {
  for(const std::filesystem::path& folder : contentLibrary()) {
    std::error_code             error;
    const std::filesystem::path relative = std::filesystem::relative(file, folder, error);
    if(error || relative.empty() || relative.begin()->string() == "..")
      continue;
    const std::u8string text = relative.generic_u8string();
    return std::string(text.begin(), text.end());
  }
  return {};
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

  // the search, Posed only, and the tools
  m_search = new QLineEdit;
  m_search->setPlaceholderText(tr("Search bones"));
  m_search->setClearButtonEnabled(true);
  m_onlyPosed = toolButton(tr("Posed only"), tr("List only the bones posed away from how the figure loaded"));
  m_onlyPosed->setCheckable(true);
  m_onlyPosed->setChecked(QSettings().value(kOnlyPosedKey, false).toBool());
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
  m_turnStep->setDecimals(1);
  m_turnStep->setToolTip(tr("A snapped turn's step"));
  m_turnStep->setValue(saved.value(kTurnStepKey, double(session::GizmoOptions{}.rotateStep)).toDouble());
  m_moveStep = new QDoubleSpinBox;
  m_moveStep->setRange(kLeastMoveStep, kMostMoveStep);
  m_moveStep->setDecimals(kMoveStepPlaces);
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

  m_tree = new QTreeWidget;
  m_tree->setHeaderHidden(true);
  m_tree->setColumnCount(1);
  m_tree->setMinimumHeight(kTreeMinHeight);
  m_tree->setUniformRowHeights(true);

  // the picked bone's channels
  m_boneBox      = new QWidget;
  m_boneTitle    = new QLabel;
  m_resetBone    = toolButton(tr("Reset bone"), tr("This bone back to how the figure loaded"));
  auto* boneHead = new QHBoxLayout;
  boneHead->setContentsMargins(0, 0, 0, 0);
  boneHead->addWidget(m_boneTitle, 1);
  boneHead->addWidget(m_resetBone);
  m_axes = new QGridLayout;
  m_axes->setContentsMargins(0, 0, 0, 0);
  m_axes->setColumnStretch(1, 1);
  auto* boneColumn = new QVBoxLayout(m_boneBox);
  boneColumn->setContentsMargins(0, 0, 0, 0);
  boneColumn->addLayout(boneHead);
  boneColumn->addLayout(m_axes);

  m_controls   = new QWidget;
  auto* column = new QVBoxLayout(m_controls);
  column->setContentsMargins(0, 0, 0, 0);
  column->addLayout(searchRow);
  column->addLayout(tools);
  column->addLayout(moreTools);
  column->addLayout(gizmoRow);
  column->addWidget(hint);
  column->addWidget(m_tree, 1);
  column->addWidget(m_boneBox);
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(m_targetRow);
  layout->addWidget(m_empty);
  layout->addWidget(m_controls, 1);

  // what each control does
  connect(m_search, &QLineEdit::textChanged, this, [this] { showTree(); });
  connect(m_onlyPosed, &QToolButton::toggled, this, [this](bool on) {
    QSettings().setValue(kOnlyPosedKey, on);
    showTree();
  });
  connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
    const int bone = item->data(0, kBoneRole).toInt();
    if(bone != kNoBone && m_prop != kNoProp)
      m_session.selectBone(m_prop, uint32_t(bone));
  });
  // a group the user opens or closes stays so, but not one a search opened
  const auto keepOpen = [this](QTreeWidgetItem* item, bool open) {
    if(item->data(0, kBoneRole).toInt() == kNoBone && !m_narrowed)
      QSettings().setValue(kGroupOpenKey + item->data(0, Qt::UserRole + 1).toString(), open);
  };
  connect(m_tree, &QTreeWidget::itemExpanded, this, [keepOpen](QTreeWidgetItem* item) { keepOpen(item, true); });
  connect(m_tree, &QTreeWidget::itemCollapsed, this, [keepOpen](QTreeWidgetItem* item) { keepOpen(item, false); });
  connect(m_load, &QToolButton::clicked, this, [this] { loadPreset(); });
  const auto mirrored = [this](int how) {
    const daz::ShapeValues* now = values();
    if(!now)
      return;
    if(how == 0)
      apply(daz::mirrorChanges(*now, *rig()), "Mirror pose");
    else
      apply(daz::symmetryChanges(*now, *rig(), how == 1), how == 1 ? "Pose the right as the left" : "Pose the left as the right");
  };
  connect(m_mirror, &QToolButton::clicked, this, [mirrored] { mirrored(0); });
  mirrorMenu->addAction(tr("Mirror the pose"), this, [mirrored] { mirrored(0); })->setToolTip(tr("Swap the left and right sides of the pose"));
  mirrorMenu->addAction(tr("Pose the right as the left"), this, [mirrored] { mirrored(1); })
      ->setToolTip(tr("Each right bone takes its left counterpart's pose, mirrored"));
  mirrorMenu->addAction(tr("Pose the left as the right"), this, [mirrored] { mirrored(2); })
      ->setToolTip(tr("Each left bone takes its right counterpart's pose, mirrored"));
  mirrorMenu->setToolTipsVisible(true);
  connect(m_reset, &QToolButton::clicked, this, [this] {
    if(const daz::ShapeValues* now = values())
      apply(daz::resetChanges(*now, *rig()), "Reset pose");
  });
  connect(m_default, &QToolButton::clicked, this, [this] {
    if(const daz::ShapeValues* now = values())
      apply(daz::defaultPoseChanges(*now, *rig()), "Default pose");
  });
  connect(m_eyes, &QToolButton::clicked, this, [this] {
    m_sendTimer.stop();
    send();
    m_session.aimEyes(m_prop);
  });
  connect(m_copy, &QToolButton::clicked, this, [this] {
    if(const daz::ShapeValues* now = values())
      QApplication::clipboard()->setText(poseText(daz::copiedPose(*now, *rig())));
    showValues();
  });
  connect(m_paste, &QToolButton::clicked, this, [this] {
    if(const auto pose = poseFromText(QApplication::clipboard()->text()))
      apply(*pose, "Paste pose");
  });
  connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [this] { showValues(); });
  connect(m_resetBone, &QToolButton::clicked, this, [this] {
    const daz::ShapeValues* now = values();
    if(now && m_bone && *m_bone < rig()->bones.size()) {
      const daz::PoseBone& bone = rig()->bones[*m_bone];
      apply(daz::boneResetChanges(*now, bone), std::format("Reset {}", bone.label));
    }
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
  if(!shown) {
    m_sendTimer.stop();
    send();  // what waits isn't lost to a tab changed
  }
  m_session.setPosing(shown);
}

const daz::ShapeValues* PosePanel::values() const {
  const doc::Prop* prop = m_prop != kNoProp ? m_session.document().scene->find(m_prop) : nullptr;
  return prop && prop->figure == m_figure && prop->shaping ? prop->shaping.get() : nullptr;
}

const daz::PoseRig* PosePanel::rig() const {
  return m_figure ? &m_figure->poseRig() : nullptr;
}

void PosePanel::refresh() {
  takeFigure();
  showTree();
  showBone();
  showValues();
}

void PosePanel::takeFigure() {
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
  uint32_t target = kNoProp;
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
  {
    const QSignalBlocker quiet(m_target);
    const auto           at = std::ranges::find(m_targets, target);
    m_target->setCurrentIndex(at == m_targets.end() ? -1 : int(at - m_targets.begin()));
    m_target->setPlaceholderText(tr("Choose…"));
  }
  m_targetRow->setVisible(m_targets.size() > 1);

  // what was set goes to the figure it was set on, before another is taken
  if(target != m_prop) {
    m_sendTimer.stop();
    send();
  }
  const doc::Prop* prop = scene.find(target);
  m_prop                = prop ? prop->id : kNoProp;
  if(!prop || prop->figure != m_figure)
    m_pending.clear();
  m_figure = prop ? prop->figure : nullptr;
  m_empty->setVisible(!m_figure);
  m_controls->setVisible(m_figure != nullptr);
}

void PosePanel::showTree() {
  const daz::ShapeValues* now = values();
  if(!now) {
    m_tree->clear();
    m_listed.clear();
    m_listedFigure.reset();
    return;
  }
  const std::string                filter   = m_search->text().trimmed().toStdString();
  const bool                       narrowed = !filter.empty() || m_onlyPosed->isChecked();
  const std::vector<PoseListGroup> listed   = poseList(*rig(), *now, filter, m_onlyPosed->isChecked());
  const std::optional<uint32_t>    picked   = m_session.selected() == m_prop ? m_session.selectedBone() : std::nullopt;
  if(listed != m_listed || m_figure != m_listedFigure || narrowed != m_narrowed) {
    m_listed       = listed;
    m_listedFigure = m_figure;
    m_narrowed     = narrowed;
    m_shownBone.reset();
    const QSignalBlocker quiet(m_tree);
    m_tree->clear();
    const QSettings saved;
    for(const PoseListGroup& group : m_listed) {
      const QString name =
          QString::fromUtf8(daz::poseGroupLabel(group.group).data(), qsizetype(daz::poseGroupLabel(group.group).size()));
      auto* title = new QTreeWidgetItem(m_tree, {tr("%1 (%2)").arg(name).arg(group.bones.size())});
      title->setData(0, kBoneRole, kNoBone);
      title->setData(0, Qt::UserRole + 1, name);
      QFont bold = title->font(0);
      bold.setBold(true);
      title->setFont(0, bold);
      title->setFlags(Qt::ItemIsEnabled);
      for(const uint32_t b : group.bones) {
        const daz::PoseBone& bone = rig()->bones[b];
        auto*                item = new QTreeWidgetItem(title, {QString::fromStdString(bone.label)});
        item->setData(0, kBoneRole, int(b));
        item->setToolTip(
            0, tr("%1 (%2): pick it for the gizmo").arg(QString::fromStdString(bone.label), QString::fromStdString(bone.name)));
      }
      const bool open = narrowed ? true : saved.value(kGroupOpenKey + name, poseGroupOpenAtFirst(group.group, false)).toBool();
      title->setExpanded(open);
    }
  }
  // the bones posed in the accent's colour, the one picked chosen and brought into view
  const QBrush         accent = palette().brush(QPalette::Highlight);
  const QSignalBlocker quiet(m_tree);
  QTreeWidgetItem*     current = nullptr;
  for(int g = 0; g < m_tree->topLevelItemCount(); ++g) {
    QTreeWidgetItem* title = m_tree->topLevelItem(g);
    for(int c = 0; c < title->childCount(); ++c) {
      QTreeWidgetItem* item = title->child(c);
      const auto       b    = uint32_t(item->data(0, kBoneRole).toInt());
      const bool       on   = daz::posed(*now, rig()->bones[b]);
      QFont            font = item->font(0);
      if(font.bold() != on) {
        font.setBold(on);
        item->setFont(0, font);
      }
      item->setForeground(0, on ? accent : palette().brush(QPalette::Text));
      if(picked == b)
        current = item;
    }
  }
  if(current) {
    m_tree->setCurrentItem(current);
    if(picked != m_shownBone) {
      current->parent()->setExpanded(true);
      m_tree->scrollToItem(current);
    }
  } else
    m_tree->setCurrentItem(nullptr);
  m_shownBone = picked;
}

void PosePanel::showBone() {
  const std::optional<uint32_t> picked = values() && m_session.selected() == m_prop ? m_session.selectedBone() : std::nullopt;
  const bool valid = picked && rig() && *picked < rig()->bones.size();
  if(valid && picked == m_bone && !m_rows.empty())
    return;
  // another bone: what waits of this one goes first
  m_sendTimer.stop();
  send();
  m_bone = valid ? picked : std::nullopt;
  for(AxisRow& row : m_rows) {
    delete row.label;
    delete row.slider;
    delete row.number;
  }
  m_rows.clear();
  m_boneBox->setVisible(m_bone.has_value());
  if(!m_bone)
    return;
  const daz::PoseBone& bone = rig()->bones[*m_bone];
  m_boneTitle->setText(tr("<b>%1</b>").arg(QString::fromStdString(bone.label).toHtmlEscaped()));
  m_boneTitle->setToolTip(QString::fromStdString(bone.name));
  for(const daz::PoseAxis& axis : bone.axes) {
    const size_t r = m_rows.size();
    AxisRow      row{.axis = axis, .range = poseAxisRange(axis)};
    row.label  = new QLabel(poseAxisLabel(axis));
    row.slider = new QSlider(Qt::Horizontal);
    row.slider->setRange(0, int(std::lround((row.range.max - row.range.min) / row.range.step)));
    row.number = new QDoubleSpinBox;
    row.number->setDecimals(row.range.decimals);
    row.number->setSingleStep(row.range.step);
    // the number takes what the channel takes: its limits where it is clamped
    row.number->setRange(axis.clamped ? axis.min : -daz::kUnlimited, axis.clamped ? axis.max : daz::kUnlimited);
    row.number->setKeyboardTracking(false);
    static constexpr std::string_view kKinds[] = {"rotation", "translation", "scale"};
    static constexpr std::string_view kAxes[]  = {"x", "y", "z", "general"};
    const QString tip = tr("%1 %2 %3 (%4…%5). Double-click the slider to reset it")
                            .arg(QString::fromStdString(bone.name), QString::fromUtf8(kKinds[size_t(axis.motion)].data()),
                                 QString::fromUtf8(kAxes[size_t(axis.axis)].data()))
                            .arg(double(axis.min))
                            .arg(double(axis.max));
    for(QWidget* part : std::initializer_list<QWidget*>{row.label, row.slider, row.number})
      part->setToolTip(tip);
    m_axes->addWidget(row.label, int(r), 0);
    m_axes->addWidget(row.slider, int(r), 1);
    m_axes->addWidget(row.number, int(r), 2);
    const auto fromTrack = [range = row.range](int place) { return range.min + double(place) * range.step; };
    connect(row.slider, &QSlider::sliderPressed, this,
            [this, r, fromTrack] { set(r, fromTrack(m_rows[r].slider->value()), Setting::DragStart); });
    connect(row.slider, &QSlider::valueChanged, this, [this, r, fromTrack](int place) {
      set(r, fromTrack(place), m_rows[r].slider->isSliderDown() ? Setting::Drag : Setting::Step);
    });
    connect(row.slider, &QSlider::sliderReleased, this,
            [this, r, fromTrack] { set(r, fromTrack(m_rows[r].slider->value()), Setting::DragEnd); });
    connect(row.number, &QDoubleSpinBox::valueChanged, this, [this, r](double value) { set(r, value, Setting::Step); });
    // a double-click on the slider puts it back as the figure loaded
    row.slider->installEventFilter(new EventHook(row.slider, [this, r](QEvent* event) {
      if(event->type() != QEvent::MouseButtonDblClick)
        return false;
      set(r, m_rows[r].axis.initial, Setting::Typed);
      return true;
    }));
    m_rows.push_back(row);
  }
}

void PosePanel::showValues() {
  const daz::ShapeValues* now = values();
  const bool              any = now && daz::posedCount(*now, *rig()) > 0;
  m_onlyPosed->setText(now ? tr("Posed only (%1)").arg(daz::posedCount(*now, *rig())) : tr("Posed only"));
  m_mirror->setEnabled(any);
  m_reset->setEnabled(any);
  m_default->setEnabled(now && !daz::defaultPoseChanges(*now, *rig()).empty());
  m_eyes->setEnabled(now && std::ranges::any_of(rig()->bones, [](const daz::PoseBone& bone) {
                       return daz::isEyeBone(bone.name) && bone.find(daz::Motion::Rotation, 0);
                     }));
  m_copy->setEnabled(now != nullptr);
  m_paste->setEnabled(now && poseFromText(QApplication::clipboard()->text()).has_value());
  if(!now || !m_bone)
    return;
  const daz::PoseBone& bone = rig()->bones[*m_bone];
  m_resetBone->setEnabled(daz::posed(*now, bone));
  for(size_t r = 0; r < m_rows.size(); ++r) {
    AxisRow&    row     = m_rows[r];
    const auto  waiting = m_pending.find(r);
    const float value   = waiting != m_pending.end() ? waiting->second : daz::poseValueOf(*now, bone, row.axis);
    // the slider under the pointer is the user's: it isn't moved under them
    if(!row.slider->isSliderDown()) {
      const QSignalBlocker quiet(row.slider);
      row.slider->setValue(
          int(std::lround((std::clamp(double(value), row.range.min, row.range.max) - row.range.min) / row.range.step)));
    }
    if(!row.number->hasFocus()) {
      const QSignalBlocker quiet(row.number);
      row.number->setValue(value);
    }
    QFont font = row.label->font();
    font.setBold(value != row.axis.initial);
    row.label->setFont(font);
  }
}

void PosePanel::set(size_t row, double value, Setting how) {
  if(row >= m_rows.size() || !values())
    return;
  // what waits of another gesture, or another channel, goes first: an undo step of its own
  const bool keys = how == Setting::Step;
  if(!m_pending.empty()
     && (how == Setting::DragStart || how == Setting::Typed || keys != m_pendingKeys || !m_pending.contains(row))) {
    m_sendTimer.stop();
    send();
  }
  if(how == Setting::DragStart || how == Setting::Typed)
    ++m_gesture;
  m_pendingKeys  = keys;
  m_pending[row] = m_rows[row].axis.held(float(value));
  if(how == Setting::DragEnd || how == Setting::Typed) {
    m_sendTimer.stop();
    send();
  } else if(!m_sendTimer.isActive())
    m_sendTimer.start(kSendIntervalMs);
  showValues();
}

void PosePanel::send() {
  if(m_pending.empty() || !m_bone || !values()) {
    m_pending.clear();
    return;
  }
  const daz::PoseBone&        bone = rig()->bones[*m_bone];
  std::vector<daz::PoseValue> changes;
  for(const auto& [row, value] : m_pending)
    changes.push_back({.bone = bone.id, .motion = m_rows[row].axis.motion, .axis = m_rows[row].axis.axis, .value = value});
  const AxisRow& first = m_rows[m_pending.begin()->first];
  const bool     one   = m_pending.size() == 1;
  const size_t   slot  = daz::channelSlot(first.axis.motion, first.axis.axis);
  m_pending.clear();
  // a gesture of one channel (a drag, however long it pauses; a value typed) is one step, a run of key
  // steps in quick succession another
  using Merge             = doc::History::Merge;
  const std::string kind  = !one          ? std::string() :
                            m_pendingKeys ? std::format("pose {} {} {} keys", m_prop, bone.id, slot) :
                                            std::format("pose {} {} {} #{}", m_prop, bone.id, slot, m_gesture);
  const std::string label = std::format("Set {} {}", bone.label, poseAxisName(first.axis).toStdString());
  m_session.setPose(m_prop, changes, label, kind, m_pendingKeys ? Merge::Window : Merge::Gesture);
}

void PosePanel::apply(const std::vector<daz::PoseValue>& changes, const std::string& label) {
  m_sendTimer.stop();
  send();
  if(!changes.empty())
    m_session.setPose(m_prop, changes, label);
}

void PosePanel::loadPreset() {
  const std::vector<std::filesystem::path> library = contentLibrary();
  const QString start = library.empty() ? QString() : QString::fromStdWString((library.front() / kPeopleFolder).wstring());
  const QString chosen = QFileDialog::getOpenFileName(this, tr("Open a DAZ pose preset"), start, tr("DAZ pose preset (*.duf)"));
  if(chosen.isEmpty())
    return;
  const std::string file = libraryPathOf(std::filesystem::path(chosen.toStdWString()));
  if(file.empty()) {
    QMessageBox::warning(this, tr("Load pose"), tr("%1 isn't in the DAZ content library").arg(chosen));
    return;
  }
  apply({}, {});  // what waits goes first
  m_session.applyPosePreset(m_prop, file);
}

}  // namespace fv::app
