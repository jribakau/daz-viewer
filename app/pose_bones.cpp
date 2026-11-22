#include "app/pose_bones.hpp"

#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpacerItem>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace fv::app {

namespace {
// px a group's bones stand in from its heading, under its arrow (Section's), and under its last row
constexpr int kBodyIndent = 14;
constexpr int kBodyGap    = 8;
// px above each bone's name but the first: one bone's rows apart from the last's
constexpr int kBoneGap = 6;
// px kept about a bone scrolled to, so its neighbours show it is one of a list
constexpr int kScrollMargin = 24;
// The number's places as a factor: a value shown to `places` places is a whole number of 1 / this
double placesFactor(int places) {
  return std::pow(10.0, places);
}

// A slider that the wheel turns only once it has the focus (over the list, the wheel scrolls the list),
// and that a double-click puts back
class ListSlider final : public QSlider {
public:
  explicit ListSlider(std::function<void()> reset)
      : QSlider(Qt::Horizontal)
      , m_reset(std::move(reset)) {
    setFocusPolicy(Qt::StrongFocus);
  }

protected:
  void wheelEvent(QWheelEvent* event) override {
    if(hasFocus())
      QSlider::wheelEvent(event);
    else
      event->ignore();
  }
  void mouseDoubleClickEvent(QMouseEvent* event) override {
    if(event->button() != Qt::LeftButton) {
      QSlider::mouseDoubleClickEvent(event);
      return;
    }
    event->accept();
    m_reset();
  }

private:
  std::function<void()> m_reset;
};

// A number that the wheel steps only once it has the focus
class ListNumber final : public QDoubleSpinBox {
public:
  ListNumber() { setFocusPolicy(Qt::StrongFocus); }

protected:
  void wheelEvent(QWheelEvent* event) override {
    if(hasFocus())
      QDoubleSpinBox::wheelEvent(event);
    else
      event->ignore();
  }
};

QString groupName(size_t group) {
  const std::string_view label = daz::poseGroupLabel(daz::PoseGroup(group));
  return QString::fromUtf8(label.data(), qsizetype(label.size()));
}
}  // namespace

PoseBoneList::PoseBoneList(Hooks hooks)
    : m_hooks(std::move(hooks)) {
  setWidgetResizable(true);
  setFrameShape(QFrame::NoFrame);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  auto* content = new QWidget;
  m_column      = new QVBoxLayout(content);
  m_column->setContentsMargins(0, 0, 0, 0);
  m_column->setSpacing(0);
  for(size_t g = 0; g < daz::kPoseGroups; ++g) {
    Section& section = m_sections[g];
    section.box      = new QWidget;
    auto* column     = new QVBoxLayout(section.box);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    section.header = new QToolButton;
    section.header->setCheckable(true);
    section.header->setAutoRaise(true);
    section.header->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    section.header->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    QFont bold = section.header->font();
    bold.setBold(true);
    section.header->setFont(bold);
    column->addWidget(section.header);
    section.box->setVisible(false);
    m_column->addWidget(section.box);
    connect(section.header, &QToolButton::toggled, this, [this, g](bool open) {
      // only what the user opened or folded is kept: a search opening every group is no choice of theirs
      if(open != isOpen(g))
        m_open[g] = open;
      showSection(g);
      showValues(m_picked);
    });
  }
  m_column->addStretch(1);
  setWidget(content);
}

bool PoseBoneList::isOpen(size_t group) const {
  return m_open[group].value_or(poseGroupOpenAtFirst(daz::PoseGroup(group), m_narrowed));
}

size_t PoseBoneList::rowCount() const {
  size_t rows = 0;
  for(const auto& [bone, block] : m_blocks)
    rows += block.rows.size();
  return rows;
}

void PoseBoneList::setList(std::shared_ptr<const daz::PoseRig> rig, const std::vector<PoseListGroup>& listed, bool narrowed) {
  const bool another = rig != m_rig;
  m_narrowed         = narrowed;
  if(another) {
    m_rig = std::move(rig);
    m_picked.reset();
    m_held = false;  // a slider held is let go with its rows
    // the widest channel label of the rig, which every group's labels take, so their sliders line up
    m_labelWidth = 0;
    if(m_rig)
      for(const daz::PoseBone& bone : m_rig->bones)
        for(const daz::PoseAxis& axis : bone.axes)
          m_labelWidth = std::max(m_labelWidth, fontMetrics().horizontalAdvance(poseAxisLabel(axis)));
  }
  std::array<std::vector<uint32_t>, daz::kPoseGroups> bones;
  for(const PoseListGroup& group : listed)
    bones[size_t(group.group)] = group.bones;
  for(size_t g = 0; g < daz::kPoseGroups; ++g) {
    Section& section = m_sections[g];
    if(another)
      dropRows(section);  // another rig's: made again
    section.bones = std::move(bones[g]);
    showSection(g);
  }
}

void PoseBoneList::dropRows(Section& section) {
  // later, as one of its widgets may be telling of a change now; and what it still tells (a number
  // losing the focus as it goes) is dropped
  for(const uint32_t bone : section.made)
    m_blocks.erase(bone);
  section.made.clear();
  ++section.generation;
  if(section.body) {
    section.body->hide();
    section.body->deleteLater();
    section.body = nullptr;
  }
}

void PoseBoneList::showSection(size_t group) {
  Section&   section = m_sections[group];
  const bool open    = isOpen(group);
  section.box->setVisible(!section.bones.empty());
  {
    const QSignalBlocker quiet(section.header);
    section.header->setChecked(open);
  }
  section.header->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
  section.header->setText(tr("%1 (%2)").arg(groupName(group)).arg(section.bones.size()));
  const std::vector<uint32_t> wanted = open && m_rig ? section.bones : std::vector<uint32_t>{};
  if(wanted == section.made && (section.body != nullptr) == !wanted.empty())
    return;
  dropRows(section);
  if(wanted.empty())
    return;
  section.body = new QWidget;
  auto* grid   = new QGridLayout(section.body);
  grid->setContentsMargins(kBodyIndent, 0, 0, kBodyGap);
  grid->setColumnStretch(1, 1);
  grid->setColumnMinimumWidth(0, m_labelWidth);
  int row = 0;
  for(const uint32_t bone : wanted)
    row = addBlock(grid, row, group, bone);
  section.made = wanted;
  section.box->layout()->addWidget(section.body);
}

int PoseBoneList::addBlock(QGridLayout* grid, int row, size_t group, uint32_t b) {
  const daz::PoseBone& bone = m_rig->bones[b];
  // a signal of rows let go since is dropped
  const auto live = [this, group, generation = m_sections[group].generation] {
    return m_sections[group].generation == generation;
  };
  const QString label = QString::fromStdString(bone.label);
  Block         block;
  block.name = new QToolButton;
  block.name->setText(label);
  block.name->setToolTip(tr("%1 (%2): pick it for the gizmo").arg(label, QString::fromStdString(bone.name)));
  block.name->setCheckable(true);
  block.name->setAutoRaise(true);
  connect(block.name, &QToolButton::clicked, this, [this, b, live, name = block.name] {
    if(!live())
      return;
    m_hooks.pick(b);
    // pressed while picked, not by the click: a click on the bone picked already changes nothing
    if(live())
      name->setChecked(m_picked == b);
  });
  block.reset = new QToolButton;
  block.reset->setText(tr("Reset"));
  block.reset->setToolTip(tr("%1 back to how the figure loaded").arg(label));
  block.reset->setAutoRaise(true);
  connect(block.reset, &QToolButton::clicked, this, [this, b, live] {
    if(live())
      m_hooks.reset(b);
  });
  if(row > 0)
    grid->addItem(new QSpacerItem(0, kBoneGap, QSizePolicy::Minimum, QSizePolicy::Fixed), row++, 0);
  grid->addWidget(block.name, row, 0, 1, 2, Qt::AlignLeft);
  grid->addWidget(block.reset, row, 2, Qt::AlignRight);
  ++row;
  for(size_t a = 0; a < bone.axes.size(); ++a) {
    const daz::PoseAxis& axis = bone.axes[a];
    AxisRow              made{.axis = a, .range = poseAxisRange(axis)};
    made.label  = new QLabel(poseAxisLabel(axis));
    made.slider = new ListSlider([this, b, a, live] {
      if(live())
        m_hooks.set(b, a, m_rig->bones[b].axes[a].initial, PoseSetting::Typed);  // back as the figure loaded
    });
    made.slider->setRange(0, int(std::lround((made.range.max - made.range.min) / made.range.step)));
    made.number = new ListNumber;
    made.number->setDecimals(made.range.decimals);
    made.number->setSingleStep(made.range.step);
    // the number takes what the channel takes: its limits where it is clamped
    made.number->setRange(axis.clamped ? axis.min : -daz::kUnlimited, axis.clamped ? axis.max : daz::kUnlimited);
    made.number->setKeyboardTracking(false);
    const QString tip = tr("%1 %2 (%3…%4)%5. Double-click the slider to reset it")
                            .arg(QString::fromStdString(bone.name), poseChannelName(axis))
                            .arg(double(axis.min))
                            .arg(double(axis.max))
                            .arg(axis.hidden ? tr(", hidden in DAZ Studio") : QString());
    for(QWidget* part : std::initializer_list<QWidget*>{made.label, made.slider, made.number})
      part->setToolTip(tip);
    QSlider*   slider    = made.slider;
    const auto fromTrack = [range = made.range](int place) { return range.min + double(place) * range.step; };
    connect(slider, &QSlider::sliderPressed, this, [this, b, a, live] {
      if(!live())
        return;
      m_held = true;
      m_hooks.press(b, a);
    });
    connect(slider, &QSlider::valueChanged, this, [this, b, a, live, slider, fromTrack](int place) {
      if(live())
        m_hooks.set(b, a, fromTrack(place), slider->isSliderDown() ? PoseSetting::Drag : PoseSetting::Step);
    });
    connect(slider, &QSlider::sliderReleased, this, [this, b, a, live] {
      if(!live())
        return;
      m_held = false;
      m_hooks.release(b, a);
    });
    connect(made.number, &QDoubleSpinBox::valueChanged, this, [this, b, a, live](double value) {
      if(live())
        m_hooks.set(b, a, value, PoseSetting::Step);
    });
    grid->addWidget(made.label, row, 0);
    grid->addWidget(made.slider, row, 1);
    grid->addWidget(made.number, row, 2);
    ++row;
    block.rows.push_back(made);
  }
  m_blocks[b] = std::move(block);
  return row;
}

void PoseBoneList::showValues(std::optional<uint32_t> picked) {
  if(!m_rig)
    return;
  // one picked now: its group opened (and kept so, as the old app's), and it scrolled to
  const bool newly = picked != m_picked && picked && *picked < m_rig->bones.size();
  m_picked         = picked;
  if(newly) {
    const auto group = size_t(m_rig->bones[*picked].group);
    if(!isOpen(group) && std::ranges::contains(m_sections[group].bones, *picked)) {
      m_open[group] = true;
      showSection(group);
    }
  }
  const QColor accent = palette().color(QPalette::Highlight);
  const QColor text   = palette().color(QPalette::ButtonText);
  for(auto& [b, block] : m_blocks) {
    const bool on = m_hooks.posed(b);
    if(block.name->font().bold() != on) {
      QFont font = block.name->font();
      font.setBold(on);
      block.name->setFont(font);
      QPalette colours = block.name->palette();
      colours.setColor(QPalette::ButtonText, on ? accent : text);
      block.name->setPalette(colours);
    }
    if(block.name->isChecked() != (picked == b)) {
      const QSignalBlocker quiet(block.name);
      block.name->setChecked(picked == b);
    }
    block.reset->setEnabled(on);
    const daz::PoseBone& bone = m_rig->bones[b];
    for(AxisRow& row : block.rows) {
      const float value = m_hooks.value(b, row.axis);
      // the slider under the pointer is the user's, and the number typed into: neither is moved under them
      if(!row.slider->isSliderDown()) {
        const int place =
            int(std::lround((std::clamp(double(value), row.range.min, row.range.max) - row.range.min) / row.range.step));
        if(row.slider->value() != place) {
          const QSignalBlocker quiet(row.slider);
          row.slider->setValue(place);
        }
      }
      const double factor = placesFactor(row.range.decimals);
      if(!row.number->hasFocus() && row.number->value() != std::round(double(value) * factor) / factor) {
        const QSignalBlocker quiet(row.number);
        row.number->setValue(value);
      }
      const bool moved = value != bone.axes[row.axis].initial;
      if(row.label->font().bold() != moved) {
        QFont font = row.label->font();
        font.setBold(moved);
        row.label->setFont(font);
      }
    }
  }
  if(newly && m_blocks.contains(*picked))
    scrollTo(*picked);
}

void PoseBoneList::scrollTo(uint32_t bone) {
  // once laid out: its rows are placed then
  QTimer::singleShot(0, this, [this, bone] {
    const auto at = m_blocks.find(bone);
    if(at == m_blocks.end() || !widget())
      return;
    const Block&   block  = at->second;
    const int      top    = block.name->mapTo(widget(), QPoint(0, 0)).y();
    const QWidget* last   = block.rows.empty() ? static_cast<QWidget*>(block.name) : block.rows.back().slider;
    const int      bottom = last->mapTo(widget(), QPoint(0, last->height())).y();
    // its last row in view, then its name: a bone taller than the view shows from its name down
    ensureVisible(0, bottom, 0, kScrollMargin);
    ensureVisible(0, top, 0, kScrollMargin);
  });
}

}  // namespace fv::app
