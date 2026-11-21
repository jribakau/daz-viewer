#include "app/scene_panel.hpp"

#include "app/section.hpp"
#include "engine/session/session.hpp"

#include <QFormLayout>
#include <QHeaderView>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <cmath>

namespace fv::app {

namespace {
// the placement's boxes: to a millimetre within a kilometre; to a tenth of a degree, a turn either
// way; a thousandth to a thousand times its size
const Range   kPosition{.min = -1000.0, .max = 1000.0, .step = 0.01, .decimals = 3, .unit = QStringLiteral("m")};
const Range   kTurn{.min = -360.0, .max = 360.0, .step = 1.0, .decimals = 1, .unit = QStringLiteral("°")};
const Range   kScale{.min = 0.001, .max = 1000.0, .step = 0.01, .decimals = 3};
constexpr int kIdRole     = Qt::UserRole;  // an item's prop id
constexpr int kNameColumn = 0;
constexpr int kKindColumn = 1;
constexpr int kColumns    = 2;
// how many props the list shows before it scrolls: a scene's at a glance
constexpr int kListRows = 10;

// A kind as a scene file names it, as the list shows it ("character": "Character")
QString kindLabel(const std::string& kindName) {
  QString label = QString::fromStdString(kindName);
  if(!label.isEmpty())
    label[0] = label[0].toUpper();
  return label;
}

// Whether `id` stands in `ancestor`, through its parents (a loop of parents ends the walk)
bool standsIn(const doc::Scene& scene, uint32_t id, uint32_t ancestor) {
  const doc::Prop* at = scene.find(id);
  for(size_t depth = 0; at && depth <= scene.props.size(); ++depth) {
    if(at->id == ancestor)
      return true;
    at = at->parent == doc::kNoParent ? nullptr : scene.find(at->parent);
  }
  return false;
}
}  // namespace

ScenePanel::ScenePanel(session::Session& session, QWidget* parent)
    : QWidget(parent)
    , m_session(session) {
  auto* column = new QVBoxLayout(this);
  column->setContentsMargins(0, 0, 0, 0);

  auto* props = new Section(tr("Props"), QStringLiteral("scene.props"));
  column->addWidget(props);
  m_list = new QTreeWidget;
  m_list->setColumnCount(kColumns);
  m_list->setHeaderLabels({tr("Name"), tr("Kind")});
  m_list->setUniformRowHeights(true);
  m_list->header()->setStretchLastSection(false);
  m_list->header()->setSectionResizeMode(kNameColumn, QHeaderView::Stretch);
  m_list->header()->setSectionResizeMode(kKindColumn, QHeaderView::ResizeToContents);
  m_list->setMinimumHeight(m_list->fontMetrics().height() * kListRows);
  m_list->setToolTip(tr("What is in the scene, each prop under the one it stands in. Choose one to place it."));
  props->form()->addRow(m_list);
  connect(m_list, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
    m_session.select(item ? item->data(kNameColumn, kIdRole).toUInt() : doc::kNoParent);
  });

  auto* placing = new Section(tr("Placement"), QStringLiteral("scene.placement"));
  column->addWidget(placing);
  QFormLayout* form   = placing->form();
  const auto   chosen = [this]() -> const doc::Prop* { return m_session.document().scene->find(m_session.selected()); };
  const auto   any    = [chosen] { return chosen() != nullptr; };
  const auto   placed = [chosen] {
    const doc::Prop* prop = chosen();
    return prop ? prop->placement : scene::Transform{};
  };
  // a setter of a part of the chosen prop's placement: the placement with `edit` made, an undo step
  const auto place = [this, chosen](auto edit) {
    return [this, chosen, edit](auto value) {
      const doc::Prop* prop = chosen();
      if(!prop)
        return;
      scene::Transform placement = prop->placement;
      edit(placement, value);
      m_session.setPlacement(prop->id, placement);
    };
  };
  m_controls.toggle(
      form, tr("Shown"), tr("Whether it is drawn, and every prop that stands in it. A file's hidden prop is read once it is shown."),
      [chosen] {
        const doc::Prop* prop = chosen();
        return prop && prop->shown;
      },
      [this, chosen](bool shown) {
        if(const doc::Prop* prop = chosen())
          m_session.setShown(prop->id, shown);
      },
      any);
  m_controls.vector(
      form, tr("Position"), tr("Metres from the origin, or from the prop it stands in"), kPosition,
      [placed] { return placed().translation; },
      place([](scene::Transform& placement, glm::vec3 position) { placement.translation = position; }), any);
  m_controls.vector(
      form, tr("Rotation"), tr("Degrees about X, then Y, then Z"), kTurn, [placed] { return placed().eulerDeg; },
      place([](scene::Transform& placement, glm::vec3 degrees) { placement.setEuler(degrees); }), any);
  m_controls.decimal(
      form, tr("Scale"), tr("Its size, the same along all three axes: 1 as it was made"), kScale,
      [placed] {
        const glm::vec3 scale = placed().scale;
        return double(std::cbrt(scale.x * scale.y * scale.z));  // one scale shown for all three
      },
      place([](scene::Transform& placement, double scale) { placement.scale = glm::vec3(float(scale)); }), any);
  column->addStretch();
  refresh();
}

void ScenePanel::refresh() {
  std::vector<Listed> listed;
  for(const doc::Prop& prop : m_session.document().scene->props)
    listed.emplace_back(prop.id, prop.parent, prop.name, prop.kindName);
  if(listed != m_listed) {
    m_listed = std::move(listed);
    rebuild();
  }
  restyle();
  {
    const QSignalBlocker quiet(m_list);
    const auto           found = m_items.find(m_session.selected());
    m_list->setCurrentItem(found == m_items.end() ? nullptr : found->second);
  }
  m_controls.refresh();
}

void ScenePanel::rebuild() {
  const QSignalBlocker quiet(m_list);
  m_list->clear();
  m_items.clear();
  const doc::Scene& scene = *m_session.document().scene;
  // a parent may come after its children: every item first, then each under its parent
  for(const doc::Prop& prop : scene.props) {
    auto* item = new QTreeWidgetItem(QStringList{QString::fromStdString(prop.name), kindLabel(prop.kindName)});
    item->setData(kNameColumn, kIdRole, prop.id);
    m_items[prop.id] = item;
  }
  for(const doc::Prop& prop : scene.props) {
    const auto parent = m_items.find(prop.parent);
    // under its parent, unless the parent stands in it (a loop of parents): then at the top
    if(prop.parent != doc::kNoParent && parent != m_items.end() && !standsIn(scene, prop.parent, prop.id))
      parent->second->addChild(m_items[prop.id]);
    else
      m_list->addTopLevelItem(m_items[prop.id]);
  }
  m_list->expandAll();
}

void ScenePanel::restyle() {
  const doc::Scene& scene  = *m_session.document().scene;
  const QBrush      hidden = palette().brush(QPalette::Disabled, QPalette::Text);
  for(const doc::Prop& prop : scene.props) {
    QTreeWidgetItem* item = m_items[prop.id];
    if(!item)
      continue;
    const bool drawn = doc::drawn(scene, prop);
    const bool unread = drawn && !prop.model && (prop.kind == doc::Prop::Kind::Model || prop.kind == doc::Prop::Kind::Daz);
    QString tip  = QString::fromStdWString(prop.source.wstring());
    QFont   font = item->font(kNameColumn);
    font.setItalic(unread);
    for(int column = 0; column < kColumns; ++column) {
      item->setFont(column, font);
      item->setData(column, Qt::ForegroundRole, drawn ? QVariant() : QVariant(hidden));
    }
    if(!drawn)
      tip = prop.shown ? tr("Hidden with the prop it stands in") : tr("Hidden");
    else if(unread)
      tip = m_session.reading(prop.id) ? tr("Being read…") : tr("It couldn't be read: nothing of it is drawn");
    item->setToolTip(kNameColumn, tip);
  }
}

}  // namespace fv::app
