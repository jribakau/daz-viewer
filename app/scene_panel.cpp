#include "app/scene_panel.hpp"

#include "app/folders.hpp"
#include "app/light_fields.hpp"
#include "app/prop_tree.hpp"
#include "app/section.hpp"
#include "engine/daz/editable.hpp"
#include "engine/daz/library.hpp"
#include "engine/daz/pose.hpp"
#include "engine/session/session.hpp"

#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>
#include <span>

namespace fv::app {

namespace {
// the placement's boxes: to a millimetre within a kilometre; to a tenth of a degree, a turn either
// way; a thousandth to a thousand times its size
const Range   kPosition{.min = -1000.0, .max = 1000.0, .step = 0.01, .decimals = 3, .unit = QStringLiteral("m")};
const Range   kTurn{.min = -360.0, .max = 360.0, .step = 1.0, .decimals = 1, .unit = QStringLiteral("°")};
const Range   kScale{.min = 0.001, .max = 1000.0, .step = 0.01, .decimals = 3};
constexpr int kNameColumn = 0;
constexpr int kKindColumn = 1;
constexpr int kColumns    = 2;
// how many props the list shows before it scrolls: a scene's at a glance; and the Chosen section's list
// of them, a handful
constexpr int kListRows    = 10;
constexpr int kMembersRows = 6;
// the buttons of several props chosen, to a row
constexpr int kSeveralColumns = 2;
// What a DAZ prop may be treated as, as a scene file names its kind (the old app's TREAT_AS), and how
// the Scene tab shows them
constexpr const char* kTreatAs[] = {"character", "creature", "vehicle", "set", "prop"};
constexpr const char* kTreatAsShown[] = {QT_TRANSLATE_NOOP("ScenePanel", "Character"),
                                         QT_TRANSLATE_NOOP("ScenePanel", "Creature"), QT_TRANSLATE_NOOP("ScenePanel", "Vehicle"),
                                         QT_TRANSLATE_NOOP("ScenePanel", "Set"), QT_TRANSLATE_NOOP("ScenePanel", "Prop")};
// where a model file was last added from, for the next (QSettings)
constexpr char kModelFolderKey[] = "scene/modelFolder";
// a model file's extensions Add › Model file takes (the old app's MODEL_EXTENSIONS, but for the OBJ and
// NIF files no reader reads yet), lower case: a glTF's, and a DAZ file of the content library
constexpr const char* kGltfExtensions[] = {"gltf", "glb"};
constexpr const char* kDazExtensions[]  = {"duf", "dsf"};
// two scales this close along each axis are one scale for all three
constexpr float kEvenScale = 1e-6f;

// A kind as a scene file names it, as the list shows it ("character": "Character"); a light by its type,
// a model by its format
QString kindLabel(const doc::Prop& prop) {
  if(prop.kind == doc::Prop::Kind::Light && prop.light) {
    using Type      = scene::Light::Type;
    const Type type = prop.light->light.type;
    return type == Type::Spot        ? QObject::tr("Spot light") :
           type == Type::Directional ? QObject::tr("Directional light") :
                                       QObject::tr("Point light");
  }
  if(prop.kind == doc::Prop::Kind::Model)
    return QObject::tr("glTF model");
  QString label = QString::fromStdString(prop.kindName);
  if(!label.isEmpty())
    label[0] = label[0].toUpper();
  return label;
}

// What prop `prop` holds, a line of the Model section each
QString statsOf(const doc::Prop& prop) {
  const scene::Model& model     = *prop.model;
  uint64_t            triangles = 0;
  for(const scene::Part& part : model.parts)
    triangles += part.triangleCount();
  QString text = QObject::tr("Format: %1\nMeshes: %2\nTriangles: %L3\nMaterials: %4")
                     .arg(prop.kind == doc::Prop::Kind::Daz ?
                              QObject::tr("DAZ · %1").arg(kindLabel(prop)) :
                              QFileInfo(QString::fromStdWString(prop.source.wstring())).suffix().toUpper())
                     .arg(model.vertices.size())
                     .arg(triangles)
                     .arg(model.materials.size());
  if(prop.figure)
    text += QObject::tr("\nBones: %1\nMorphs: %2").arg(prop.figure->poseRig().bones.size()).arg(prop.figure->dials().size());
  return text;
}

bool evenScale(const glm::vec3& s) {
  return std::abs(s.x - s.y) < kEvenScale && std::abs(s.y - s.z) < kEvenScale;
}

// Whether `prop` is sized by its scale: what has surfaces, and a group (the old PropInspector's); a
// camera's and a light's would change nothing that shows
bool scalable(const doc::Prop& prop) {
  using Kind = doc::Prop::Kind;
  return prop.kind == Kind::Model || prop.kind == Kind::Daz || prop.kind == Kind::Group;
}

// The props of `scene` that are `ids` or stand in one of them, through a list of each prop's children
// made once (a loop of parents ends where it closes)
std::set<uint32_t> withWhatStandsIn(const doc::Scene& scene, const std::vector<uint32_t>& ids) {
  std::multimap<uint32_t, uint32_t> children;
  for(const doc::Prop& prop : scene.props)
    children.emplace(prop.parent, prop.id);
  std::set<uint32_t>    out;
  std::vector<uint32_t> next(ids.begin(), ids.end());
  while(!next.empty()) {
    const uint32_t id = next.back();
    next.pop_back();
    if(!out.insert(id).second)
      continue;
    for(auto [at, end] = children.equal_range(id); at != end; ++at)
      next.push_back(at->second);
  }
  return out;
}

// What a combo box offers: each entry's text and its prop
using Offered = std::vector<std::pair<QString, uint32_t>>;
// Fills `box` with `offered`, after `placeholder` (an entry of no prop; empty for none), unless it holds
// them already
void offer(QComboBox* box, const QString& placeholder, const Offered& offered) {
  const int first = placeholder.isEmpty() ? 0 : 1;
  bool      same  = box->count() == first + int(offered.size()) && (first == 0 || box->itemText(0) == placeholder);
  for(int i = first; same && i < box->count(); ++i)
    same = box->itemText(i) == offered[size_t(i - first)].first
           && box->itemData(i).toUInt() == offered[size_t(i - first)].second;
  if(same)
    return;
  box->clear();
  if(first == 1)
    box->addItem(placeholder);
  for(const auto& [text, id] : offered)
    box->addItem(text, id);
}

// Whether `path` names a DAZ file by its extension
bool isDazFile(const QString& path) {
  const QString extension = QFileInfo(path).suffix().toLower();
  return std::ranges::any_of(kDazExtensions, [&](const char* daz) { return extension == QLatin1String(daz); });
}
}  // namespace

ScenePanel::ScenePanel(session::Session& session, std::function<void()> showLibrary, QWidget* parent)
    : QWidget(parent)
    , m_session(session)
    , m_showLibrary(std::move(showLibrary)) {
  auto* column = new QVBoxLayout(this);
  column->setContentsMargins(0, 0, 0, 0);

  // ---- the list
  auto*        props = new Section(tr("Props"), QStringLiteral("scene.props"));
  QFormLayout* form  = props->form();
  column->addWidget(props);
  auto* tools = new QWidget;
  auto* row   = new QHBoxLayout(tools);
  row->setContentsMargins(0, 0, 0, 0);
  auto* add = new QToolButton;
  add->setText(tr("Add"));
  add->setToolTip(tr("Add a model file, something from the Library, a group, a camera where the view is, or a light"));
  add->setPopupMode(QToolButton::InstantPopup);
  auto* addMenu = new QMenu(add);
  fillAddMenu(addMenu);
  add->setMenu(addMenu);
  auto* duplicate = new QPushButton(tr("Duplicate"));
  duplicate->setToolTip(tr("A copy of each prop chosen, where it stands (Ctrl+D)"));
  connect(duplicate, &QPushButton::clicked, this, [this] { m_session.duplicateProps(chosen()); });
  auto* remove = new QPushButton(tr("Remove"));
  remove->setToolTip(tr("Remove the props chosen from the scene (Delete); Undo brings them back as they were"));
  connect(remove, &QPushButton::clicked, this, [this] { removeChosen(); });
  row->addWidget(add);
  row->addWidget(duplicate);
  row->addWidget(remove);
  row->addStretch();
  form->addRow(tools);

  auto* filter = new QWidget;
  auto* find   = new QHBoxLayout(filter);
  find->setContentsMargins(0, 0, 0, 0);
  m_kinds = new QComboBox;
  m_kinds->setToolTip(tr("Show one kind of prop alone"));
  m_search = new QLineEdit;
  m_search->setPlaceholderText(tr("Find a prop"));
  m_search->setClearButtonEnabled(true);
  m_search->setToolTip(tr("Show the props whose name has this in it"));
  find->addWidget(m_kinds);
  find->addWidget(m_search, 1);
  form->addRow(filter);
  connect(m_kinds, &QComboBox::currentIndexChanged, this, [this] { rebuild(); });
  connect(m_search, &QLineEdit::textChanged, this, [this] { rebuild(); });

  m_list = new PropTree;
  m_list->setColumnCount(kColumns);
  m_list->setHeaderLabels({tr("Name"), tr("Kind")});
  m_list->setUniformRowHeights(true);
  m_list->header()->setStretchLastSection(false);
  m_list->header()->setSectionResizeMode(kNameColumn, QHeaderView::Stretch);
  m_list->header()->setSectionResizeMode(kKindColumn, QHeaderView::ResizeToContents);
  m_list->setMinimumHeight(m_list->fontMetrics().height() * kListRows);
  m_list->setContextMenuPolicy(Qt::CustomContextMenu);
  m_list->setToolTip(
      tr("What is in the scene, each prop under the one it stands in. Ctrl+click chooses several, Shift+click the "
         "rows between; a double click or F2 renames, the box shows or hides. Drag a prop onto another to put it "
         "in it, onto the space below the props to take it out."));
  form->addRow(m_list);
  m_empty =
      new QLabel(tr("The scene is empty. Add figures, props and sets from the Library, a model file, and cameras, lights "
                    "and groups with Add."));
  m_empty->setWordWrap(true);
  form->addRow(m_empty);
  connect(m_list, &QTreeWidget::itemSelectionChanged, this, [this] {
    if(m_rebuilding)
      return;
    const std::vector<uint32_t> ids = m_list->chosenIds();
    m_session.setSelected(ids.empty() ? 0 : ids.front());
    refreshInspector();
  });
  connect(m_list, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) { rowEdited(item, column); });
  connect(m_list, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) { showRowMenu(at); });
  // once the drop is done with: the list is made again from the document
  m_list->setDropped([this](std::vector<uint32_t> ids, uint32_t onto) {
    QMetaObject::invokeMethod(this, [this, ids = std::move(ids), onto] { m_session.setParent(ids, onto); }, Qt::QueuedConnection);
  });
  m_list->setCanDrop([this](const std::vector<uint32_t>& ids, uint32_t onto) {
    const doc::Scene& scene = *m_session.document().scene;
    if(onto == doc::kNoParent)  // into the world: what stands in something
      return std::ranges::any_of(ids,
                                 [&](uint32_t id) { return scene.find(id) && scene.find(id)->parent != doc::kNoParent; });
    return !std::ranges::any_of(ids, [&](uint32_t id) { return doc::standsIn(scene, onto, id); });
  });

  // ---- the prop selected
  m_one           = new QWidget;
  auto* oneColumn = new QVBoxLayout(m_one);
  oneColumn->setContentsMargins(0, 0, 0, 0);
  auto* head = new QHBoxLayout;
  m_title    = new QLabel;
  m_title->setTextFormat(Qt::RichText);
  m_frame = new QPushButton(tr("Frame"));
  m_frame->setToolTip(tr("Frame this prop in the view, from where the view looks"));
  connect(m_frame, &QPushButton::clicked, this, [this] { m_session.frameProp(m_session.selected()); });
  m_look = new QPushButton;
  connect(m_look, &QPushButton::clicked, this, [this] {
    const uint32_t id = m_session.selected();
    m_session.lookThrough(m_session.viewCamera() == id ? 0 : id);
  });
  head->addWidget(m_title, 1);
  head->addWidget(m_frame);
  head->addWidget(m_look);
  oneColumn->addLayout(head);

  const auto prop   = [this]() -> const doc::Prop* { return m_session.document().scene->find(m_session.selected()); };
  const auto any    = [prop] { return prop() != nullptr; };
  const auto placed = [prop] { return prop() ? prop()->placement : scene::Transform{}; };
  const auto place  = [this, prop](auto edit) {
    return [this, prop, edit](auto value) {
      const doc::Prop* chosen = prop();
      if(!chosen)
        return;
      scene::Transform placement = chosen->placement;
      edit(placement, value);
      m_session.setPlacement(chosen->id, placement);
    };
  };
  auto*        placing = new Section(tr("Placement"), QStringLiteral("scene.placement"));
  QFormLayout* pf      = placing->form();
  oneColumn->addWidget(placing);
  QStringList treatAs;
  for(const char* kind : kTreatAsShown)
    treatAs << tr(kind);
  const auto daz = [prop] { return prop() && prop()->kind == doc::Prop::Kind::Daz; };
  m_controls.choice(
      pf, tr("Treat as"),
      tr("What this DAZ asset is to the app: a character or a creature wears and is posed; a set, a vehicle or a prop is "
         "placed. The scene file keeps it."),
      treatAs,
      [prop] {
        const doc::Prop* p = prop();
        const auto found   = p ? std::ranges::find_if(kTreatAs, [&](const char* kind) { return p->kindName == kind; }) :
                                 std::end(kTreatAs);
        return found == std::end(kTreatAs) ? -1 : int(found - std::begin(kTreatAs));
      },
      [this](int i) { m_session.setKindName(m_session.selected(), kTreatAs[size_t(i)]); }, daz);
  const int treatRow = pf->rowCount() - 1;
  m_controls.onRefresh([pf, treatRow, daz] { pf->setRowVisible(treatRow, daz()); });
  m_parent = new QComboBox;
  m_parent->setToolTip(
      tr("What it stands in: it moves with it, and its place below is in it. It stays where it is in the "
         "world when this changes."));
  pf->addRow(tr("Stands in"), m_parent);
  connect(m_parent, &QComboBox::activated, this,
          [this](int i) { m_session.setParent({m_session.selected()}, m_parent->itemData(i).toUInt()); });
  m_controls.toggle(
      pf, tr("Shown"), tr("Whether it is drawn, and every prop that stands in it. A file's hidden prop is read once it is shown."),
      [prop] { return prop() && prop()->shown; }, [this](bool shown) { m_session.setShown(m_session.selected(), shown); }, any);
  m_controls.vector(
      pf, tr("Position"), tr("Metres from the origin, or from the prop it stands in"), kPosition,
      [placed] { return placed().translation; },
      place([](scene::Transform& placement, glm::vec3 position) { placement.translation = position; }), any);
  m_controls.vector(
      pf, tr("Rotation"), tr("Degrees about X, then Y, then Z"), kTurn, [placed] { return placed().eulerDeg; },
      place([](scene::Transform& placement, glm::vec3 degrees) { placement.setEuler(degrees); }), any);
  // a camera's or a light's size changes nothing that shows: no scale for them
  const auto sized = [prop] { return prop() && scalable(*prop()); };
  m_controls.vector(
      pf, tr("Scale"), tr("Its size along each of its axes: 1 as it was made"), kScale,
      [placed] { return placed().scale; }, place([this](scene::Transform& placement, glm::vec3 scale) {
        // one scale for all three: the axis typed into sets the others
        if(m_uniform && evenScale(placement.scale))
          for(glm::length_t axis = 0; axis < 3; ++axis)
            if(scale[axis] != placement.scale[axis])
              scale = glm::vec3(scale[axis]);
        placement.scale = scale;
      }),
      sized);
  const int scaleRow = pf->rowCount() - 1;
  m_controls.toggle(
      pf, tr("Uniform scale"), tr("One scale for all three axes; ticking it gives all three the X scale"),
      [this, placed] { return m_uniform && evenScale(placed().scale); },
      [this, prop, place](bool on) {
        m_uniform = on;
        if(on && prop() && !evenScale(prop()->placement.scale))
          place([](scene::Transform& placement, bool) { placement.scale = glm::vec3(placement.scale.x); })(on);
        m_controls.refresh();
      },
      sized);
  const int uniformRow = pf->rowCount() - 1;
  m_controls.onRefresh([pf, scaleRow, uniformRow, sized] {
    pf->setRowVisible(scaleRow, sized());
    pf->setRowVisible(uniformRow, sized());
  });
  auto* reset = new QPushButton(tr("Reset"));
  reset->setToolTip(tr("Back to the origin of what it stands in, unturned, at its own size"));
  connect(reset, &QPushButton::clicked, this, [this, prop] {
    if(const doc::Prop* chosen = prop())
      m_session.setPlacement(chosen->id, {});
  });
  pf->addRow(QString(), reset);
  m_aim = new QComboBox;
  m_aim->setToolTip(tr("Turn it to look at the middle of a prop, once: it doesn't follow when either moves"));
  pf->addRow(tr("Aim at"), m_aim);
  const int aimRow = pf->rowCount() - 1;
  m_controls.onRefresh([pf, aimRow, prop] {
    pf->setRowVisible(aimRow, prop() && (prop()->camera || prop()->kind == doc::Prop::Kind::Light));
  });
  connect(m_aim, &QComboBox::activated, this, [this](int i) {
    if(const uint32_t target = m_aim->itemData(i).toUInt(); target != 0)
      m_session.aimAt(m_session.selected(), target);
    m_aim->setCurrentIndex(0);
  });

  m_camera = new Section(tr("Camera"), QStringLiteral("scene.camera"));
  oneColumn->addWidget(m_camera);
  const auto camera = [prop]() -> const doc::PropCamera* {
    return prop() && prop()->camera ? &*prop()->camera : nullptr;
  };
  m_controls.toggle(
      m_camera->form(), tr("Locked"),
      tr("Looking through a locked camera, orbiting, panning and zooming don't move it, nor the view"),
      [camera] { return camera() && camera()->locked; },
      [this, camera](bool locked) {
        if(const doc::PropCamera* now = camera()) {
          doc::PropCamera changed = *now;
          changed.locked          = locked;
          m_session.setCamera(m_session.selected(), changed);
        }
      },
      [camera] { return camera() != nullptr; });
  auto* lensHint = new QLabel(tr("Its lens is the Camera tab's while the view looks through it."));
  lensHint->setWordWrap(true);
  m_camera->form()->addRow(lensHint);

  m_light = new Section(tr("Light"), QStringLiteral("scene.light"));
  oneColumn->addWidget(m_light);
  addLightFields(m_controls, m_light->form(), m_session, [this] { return m_session.selected(); });

  m_model = new Section(tr("Model"), QStringLiteral("scene.model"), false);
  oneColumn->addWidget(m_model);
  m_stats = new QLabel;
  m_stats->setTextInteractionFlags(Qt::TextSelectableByMouse);
  m_model->form()->addRow(m_stats);
  column->addWidget(m_one);

  // ---- several chosen
  m_several = new Section(tr("Chosen"), QStringLiteral("scene.chosen"));
  column->addWidget(m_several);
  m_summary = new QLabel;
  m_summary->setWordWrap(true);
  m_several->form()->addRow(m_summary);
  auto*                                                        buttons = new QWidget;
  auto*                                                        grid    = new QGridLayout(buttons);
  const std::vector<std::pair<QString, std::function<void()>>> all{
      {tr("Group"), [this] { m_session.addGroup(chosen()); }},
      {tr("Hide"), [this] { toggleChosenShown(); }},
      {tr("Duplicate"), [this] { m_session.duplicateProps(chosen()); }},
      {tr("Remove"), [this] { removeChosen(); }},
      {tr("Isolate"), [this] { toggleIsolated(); }},
  };
  grid->setContentsMargins(0, 0, 0, 0);
  for(size_t i = 0; i < all.size(); ++i) {
    auto* button = new QPushButton(all[i].first);
    connect(button, &QPushButton::clicked, this, all[i].second);
    grid->addWidget(button, int(i) / kSeveralColumns, int(i) % kSeveralColumns);
    if(i == 1)
      m_allShown = button;
  }
  m_several->form()->addRow(buttons);
  m_allParent = new QComboBox;
  m_allParent->setToolTip(tr("What they stand in, each staying where it is in the world, as when dragged onto it in the list"));
  m_several->form()->addRow(tr("Stand in"), m_allParent);
  connect(m_allParent, &QComboBox::activated, this, [this](int i) {
    const QVariant parent = m_allParent->itemData(i);
    if(parent.isValid())
      m_session.setParent(chosen(), parent.toUInt());
  });
  m_members = new QListWidget;
  m_members->setToolTip(tr("Each of them: a click chooses it alone"));
  m_members->setMaximumHeight(m_members->fontMetrics().height() * kMembersRows);
  m_several->form()->addRow(m_members);
  connect(m_members, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
    const uint32_t id = item->data(PropTree::kIdRole).toUInt();
    // made once the list is done with the click: choosing it alone shows its own inspector
    QMetaObject::invokeMethod(this, [this, id] { chooseOnly(id); }, Qt::QueuedConnection);
  });
  column->addStretch();
  refresh();
}

std::vector<uint32_t> ScenePanel::chosen() const {
  std::vector<uint32_t> ids = m_list->chosenIds();
  const uint32_t        one = m_session.selected();
  if(one != 0 && !std::ranges::contains(ids, one))
    ids = {one};  // the viewport chose it since
  return ids;
}

void ScenePanel::fillAddMenu(QMenu* menu) {
  menu->addAction(tr("Model or figure file…"), this, [this] { addModelFile(); })
      ->setToolTip(tr("Models (.gltf, .glb) and DAZ files of the content library (.duf, .dsf) beside what is there, "
                      "several at once"));
  if(m_showLibrary)
    menu->addAction(tr("From the Library…"), this, [this] { m_showLibrary(); });
  menu->addSeparator();
  menu->addAction(tr("Group"), this, [this] { m_session.addGroup(); })
      ->setToolTip(tr("An empty group where the view looks: drag props onto it to carry them together"));
  menu->addAction(tr("Camera from view"), this, [this] { m_session.addCamera(); })->setToolTip(tr("A camera where the view is now"));
  menu->addSeparator();
  using Type = scene::Light::Type;
  menu->addAction(tr("Point light"), this, [this] { m_session.addLight(Type::Point); });
  menu->addAction(tr("Spot light"), this, [this] { m_session.addLight(Type::Spot); });
  menu->addAction(tr("Directional light"), this, [this] { m_session.addLight(Type::Directional); });
  menu->setToolTipsVisible(true);
}

void ScenePanel::addToEditMenu(QMenu* menu) {
  menu->addSeparator();
  menu->addAction(tr("&Duplicate"), QKeySequence(Qt::CTRL | Qt::Key_D), this,
                  [this] { m_session.duplicateProps(chosen()); });
  menu->addAction(tr("&Group"), QKeySequence(Qt::CTRL | Qt::Key_G), this, [this] {
    if(!chosen().empty())
      m_session.addGroup(chosen());
  });
  menu->addAction(tr("U&ngroup"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G), this, [this] {
    for(const uint32_t id : chosen())
      m_session.ungroup(id);
  });
  menu->addAction(tr("Re&name"), QKeySequence(Qt::Key_F2), this, [this] { startRename(); });
  menu->addAction(tr("&Hide or show"), QKeySequence(Qt::Key_H), this, [this] { toggleChosenShown(); });
  menu->addAction(tr("&Isolate, or show everything"), QKeySequence(Qt::Key_I), this, [this] { toggleIsolated(); });
  menu->addAction(tr("Re&move"), QKeySequence::Delete, this, [this] { removeChosen(); });
  menu->addAction(tr("Select &every prop"), QKeySequence::SelectAll, this, [this] { chooseAll(); });
}

void ScenePanel::chooseAll() {
  if(m_items.empty())
    return;
  m_list->selectAll();  // the list's choice tells the session and the inspector
}

void ScenePanel::chooseOnly(uint32_t id) {
  const auto found = m_items.find(id);
  if(found == m_items.end())
    return;
  m_list->clearSelection();
  m_list->setCurrentItem(found->second);
  found->second->setSelected(true);
}

void ScenePanel::refresh() {
  std::vector<Listed> listed;
  for(const doc::Prop& prop : m_session.document().scene->props)
    listed.emplace_back(prop.id, prop.parent, prop.name, kindLabel(prop));
  if(listed != m_listed) {
    m_listed = std::move(listed);
    refillKinds();
    rebuild();
  }
  restyle();
  // the session's selection chosen in the list, unless it is among the rows chosen there
  const uint32_t              selected = m_session.selected();
  const std::vector<uint32_t> ids      = m_list->chosenIds();
  if(selected == 0 ? !ids.empty() : !std::ranges::contains(ids, selected)) {
    const QSignalBlocker quiet(m_list);
    m_rebuilding = true;
    m_list->clearSelection();
    const auto found = m_items.find(selected);
    m_list->setCurrentItem(found == m_items.end() ? nullptr : found->second);
    if(found != m_items.end())
      found->second->setSelected(true);
    m_rebuilding = false;
  }
  refreshInspector();
}

void ScenePanel::refillKinds() {
  const QString                        was = m_kinds->currentData().toString();
  std::vector<std::pair<QString, int>> kinds;  // as listed, how many
  for(const Listed& listed : m_listed) {
    const QString& kind  = std::get<3>(listed);
    const auto     found = std::ranges::find(kinds, kind, &std::pair<QString, int>::first);
    if(found == kinds.end())
      kinds.emplace_back(kind, 1);
    else
      ++found->second;
  }
  const QSignalBlocker quiet(m_kinds);
  m_kinds->clear();
  m_kinds->addItem(tr("All kinds"), QString());
  for(const auto& [kind, count] : kinds)
    m_kinds->addItem(tr("%1 (%2)").arg(kind).arg(count), kind);
  // a kind no longer in the scene: all again
  m_kinds->setCurrentIndex(std::max(m_kinds->findData(was), 0));
}

void ScenePanel::rebuild() {
  const QSignalBlocker quiet(m_list);
  m_rebuilding = true;
  m_list->clear();
  m_items.clear();
  const doc::Scene& scene    = *m_session.document().scene;
  const QString     kind     = m_kinds->currentData().toString();
  const QString     words    = m_search->text().trimmed();
  const bool        filtered = !kind.isEmpty() || !words.isEmpty();
  // a parent may come after its children: every item first, then each under its parent
  for(const doc::Prop& prop : scene.props) {
    const QString name = QString::fromStdString(prop.name);
    if((!kind.isEmpty() && kindLabel(prop) != kind) || (!words.isEmpty() && !name.contains(words, Qt::CaseInsensitive)))
      continue;
    auto* item = new QTreeWidgetItem(QStringList{name, kindLabel(prop)});
    item->setData(kNameColumn, PropTree::kIdRole, prop.id);
    item->setFlags(item->flags() | Qt::ItemIsEditable | Qt::ItemIsUserCheckable | Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled);
    item->setCheckState(kNameColumn, prop.shown ? Qt::Checked : Qt::Unchecked);
    m_items[prop.id] = item;
  }
  for(const doc::Prop& prop : scene.props) {
    const auto item = m_items.find(prop.id);
    if(item == m_items.end())
      continue;
    // found by the filter: alone, without their tree; else under its parent, unless the parent stands in
    // it (a loop of parents): then at the top
    const auto parent = m_items.find(prop.parent);
    if(!filtered && prop.parent != doc::kNoParent && parent != m_items.end() && !doc::standsIn(scene, prop.parent, prop.id))
      parent->second->addChild(item->second);
    else
      m_list->addTopLevelItem(item->second);
  }
  m_list->expandAll();
  m_list->setVisible(!scene.props.empty());
  m_empty->setVisible(scene.props.empty());
  if(const auto selected = m_items.find(m_session.selected()); selected != m_items.end()) {
    m_list->setCurrentItem(selected->second);
    selected->second->setSelected(true);
  }
  m_rebuilding = false;
}

void ScenePanel::restyle() {
  const QSignalBlocker quiet(m_list);
  m_rebuilding             = true;
  const doc::Scene& scene  = *m_session.document().scene;
  const QBrush      hidden = palette().brush(QPalette::Disabled, QPalette::Text);
  for(const doc::Prop& prop : scene.props) {
    const auto found = m_items.find(prop.id);
    if(found == m_items.end())
      continue;
    QTreeWidgetItem* item  = found->second;
    const bool       drawn = doc::drawn(scene, prop);
    const bool unread = drawn && !prop.model && (prop.kind == doc::Prop::Kind::Model || prop.kind == doc::Prop::Kind::Daz);
    QString tip  = QString::fromStdWString(prop.source.wstring());
    QFont   font = item->font(kNameColumn);
    font.setItalic(unread);
    font.setBold(prop.id == m_session.viewCamera() && prop.id != 0);  // the camera looked through
    for(int column = 0; column < kColumns; ++column) {
      item->setFont(column, font);
      item->setData(column, Qt::ForegroundRole, drawn ? QVariant() : QVariant(hidden));
    }
    item->setCheckState(kNameColumn, prop.shown ? Qt::Checked : Qt::Unchecked);
    if(!drawn)
      tip = prop.shown ? tr("Hidden with the prop it stands in") : tr("Hidden");
    else if(unread)
      tip = m_session.reading(prop.id) ? tr("Being read…") : tr("It couldn't be read: nothing of it is drawn");
    else if(prop.id == m_session.viewCamera())
      tip = tr("The view looks through it");
    item->setToolTip(kNameColumn, tip);
  }
  m_rebuilding = false;
}

void ScenePanel::rowEdited(QTreeWidgetItem* item, int column) {
  if(m_rebuilding || column != kNameColumn)
    return;
  const doc::Prop* prop = m_session.document().scene->find(PropTree::idOf(item));
  if(!prop)
    return;
  // made once the item is done with its change: the list is made again from the document, the item too
  const uint32_t id    = prop->id;
  const bool     shown = item->checkState(kNameColumn) == Qt::Checked;
  if(shown != prop->shown) {
    QMetaObject::invokeMethod(this, [this, id, shown] { m_session.setShown(id, shown); }, Qt::QueuedConnection);
    return;
  }
  const std::string name = item->text(kNameColumn).toStdString();
  if(name != prop->name)
    QMetaObject::invokeMethod(
        this,
        [this, id, name] {
          m_session.renameProp(id, name);
          // a name it didn't take (nothing but spaces) goes back to the one it has
          const doc::Prop* now  = m_session.document().scene->find(id);
          const auto       item = m_items.find(id);
          if(now && item != m_items.end() && item->second->text(kNameColumn).toStdString() != now->name) {
            const QSignalBlocker quiet(m_list);
            item->second->setText(kNameColumn, QString::fromStdString(now->name));
          }
        },
        Qt::QueuedConnection);
}

void ScenePanel::showRowMenu(const QPoint& at) {
  QTreeWidgetItem* item = m_list->itemAt(at);
  if(!item)
    return;
  if(!item->isSelected()) {
    m_list->clearSelection();
    m_list->setCurrentItem(item);
    item->setSelected(true);
  }
  const std::vector<uint32_t> ids   = chosen();
  const doc::Scene&           scene = *m_session.document().scene;
  const doc::Prop*            prop  = scene.find(PropTree::idOf(item));
  if(!prop)
    return;
  const bool several = ids.size() > 1;
  QMenu      menu(this);
  if(!several) {
    menu.addAction(tr("Frame"), this, [this, id = prop->id] { m_session.frameProp(id); })
        ->setEnabled(m_session.propBounds(prop->id).has_value());
    if(prop->camera)
      menu.addAction(m_session.viewCamera() == prop->id ? tr("Back to the free view") : tr("Look through"), this,
                     [this, id = prop->id] { m_session.lookThrough(m_session.viewCamera() == id ? 0 : id); });
  }
  const bool allShown = std::ranges::all_of(ids, [&](uint32_t id) { return scene.find(id) && scene.find(id)->shown; });
  menu.addAction(m_session.isolated().empty() ? tr("Isolate") : tr("Show everything"), this, [this] { toggleIsolated(); });
  menu.addAction(allShown ? tr("Hide") : tr("Show"), this, [this] { toggleChosenShown(); });
  menu.addSeparator();
  menu.addAction(tr("Duplicate"), this, [this, ids] { m_session.duplicateProps(ids); });
  menu.addAction(several ? tr("Group") : tr("Group it"), this, [this, ids] { m_session.addGroup(ids); });
  if(!several && prop->kind == doc::Prop::Kind::Group)
    menu.addAction(tr("Ungroup"), this, [this, id = prop->id] { m_session.ungroup(id); });
  if(!several)
    menu.addAction(tr("Rename"), this, [this] { startRename(); });
  menu.addAction(tr("Remove"), this, [this] { removeChosen(); });
  if(!several && prop->kind == doc::Prop::Kind::Daz) {
    QMenu* treat = menu.addMenu(tr("Treat as"));
    for(size_t i = 0; i < std::size(kTreatAs); ++i) {
      QAction* action = treat->addAction(tr(kTreatAsShown[i]), this,
                                         [this, id = prop->id, i] { m_session.setKindName(id, kTreatAs[i]); });
      action->setCheckable(true);
      action->setChecked(prop->kindName == kTreatAs[i]);
    }
  }
  menu.exec(m_list->viewport()->mapToGlobal(at));
}

void ScenePanel::addModelFile() {
  QSettings  settings;
  const auto patterns = [](std::span<const char* const> extensions) {
    QStringList out;
    for(const char* extension : extensions)
      out << QStringLiteral("*.%1").arg(QLatin1String(extension));
    return out.join(QLatin1Char(' '));
  };
  const QString     gltf = patterns(kGltfExtensions), daz = patterns(kDazExtensions);
  const QStringList paths =
      QFileDialog::getOpenFileNames(this, tr("Add models or figures"), settings.value(kModelFolderKey).toString(),
                                    tr("Models and figures (%1 %2);;glTF (%1);;DAZ (%2)").arg(gltf, daz));
  if(paths.isEmpty())
    return;
  settings.setValue(kModelFolderKey, QFileInfo(paths.front()).absolutePath());
  // a DAZ file by its place in the content library, as the Library adds one
  const daz::Library library(contentLibrary());
  QStringList        outside;
  for(const QString& path : paths) {
    const std::filesystem::path file(path.toStdWString());
    if(!isDazFile(path)) {
      m_session.addModel(file);
      continue;
    }
    if(const auto place = library.placeOf(file); place && place->ours)
      m_session.addDazAsset(place->path);
    else
      outside << QDir::toNativeSeparators(path);
  }
  if(!outside.isEmpty())
    QMessageBox::warning(
        this, tr("Add"),
        tr("These DAZ files aren't in the content library, so they can't be added yet:\n%1").arg(outside.join(QLatin1Char('\n'))));
}

void ScenePanel::startRename() {
  const auto found = m_items.find(m_session.selected());
  if(found == m_items.end())
    return;
  m_list->setCurrentItem(found->second);
  m_list->editItem(found->second, kNameColumn);
}

void ScenePanel::removeChosen() {
  m_session.removeProps(chosen());
}

void ScenePanel::toggleChosenShown() {
  const std::vector<uint32_t> ids   = chosen();
  const doc::Scene&           scene = *m_session.document().scene;
  const bool allShown = std::ranges::all_of(ids, [&](uint32_t id) { return scene.find(id) && scene.find(id)->shown; });
  m_session.setShown(ids, !allShown);
}

void ScenePanel::toggleIsolated() {
  if(!m_session.isolated().empty())
    m_session.setIsolated({});
  else
    m_session.setIsolated(chosen());
}

void ScenePanel::refreshInspector() {
  const doc::Scene&           scene   = *m_session.document().scene;
  const std::vector<uint32_t> ids     = m_list->chosenIds();
  const bool                  several = ids.size() > 1;
  const doc::Prop*            prop    = scene.find(m_session.selected());
  m_one->setVisible(!several && prop);
  m_several->setVisible(several);
  // what one may stand in: anything but itself and what stands in it (a loop), and what several may: none
  // of them, nor what stands in one; filled again only when that changed (an edit's every tick is a
  // document change)
  const auto fillParents = [&](QComboBox* box, const std::vector<uint32_t>& moving, std::optional<uint32_t> now) {
    const QSignalBlocker     quiet(box);
    const std::set<uint32_t> inThem = withWhatStandsIn(scene, moving);
    Offered                  offered{{tr("The world"), doc::kNoParent}};
    for(const doc::Prop& p : scene.props)
      if(!inThem.contains(p.id))
        offered.emplace_back(QString::fromStdString(p.name), p.id);
    offer(box, now ? QString() : tr("Different ones"), offered);
    box->setCurrentIndex(now ? std::max(box->findData(*now), 0) : 0);
  };
  if(!several && prop) {
    m_title->setText(QStringLiteral("<b>%1</b> · %2").arg(QString::fromStdString(prop->name).toHtmlEscaped(), kindLabel(*prop)));
    m_title->setToolTip(QString::fromStdWString(prop->source.wstring()));
    m_frame->setEnabled(m_session.propBounds(prop->id).has_value());
    const bool looking = m_session.viewCamera() == prop->id;
    m_look->setVisible(prop->camera.has_value());
    m_look->setText(looking ? tr("Free view") : tr("Look through"));
    m_look->setToolTip(looking ? tr("Back to the free view, where it was left") :
                                 tr("Look through this camera: the view's moves move it, and the Camera tab edits its lens"));
    fillParents(m_parent, {prop->id}, prop->parent);
    if(prop->camera || prop->kind == doc::Prop::Kind::Light) {
      const QSignalBlocker     quiet(m_aim);
      const std::set<uint32_t> drawn = m_session.propsDrawn();
      Offered                  offered;
      for(const doc::Prop& p : scene.props)
        if(p.id != prop->id && drawn.contains(p.id))
          offered.emplace_back(QString::fromStdString(p.name), p.id);
      offer(m_aim, tr("Choose…"), offered);
      m_aim->setCurrentIndex(0);
    }
    m_camera->setVisible(prop->camera.has_value());
    m_light->setVisible(prop->kind == doc::Prop::Kind::Light);
    m_model->setVisible(prop->model && (prop->kind == doc::Prop::Kind::Model || prop->kind == doc::Prop::Kind::Daz));
    if(prop->model)
      m_stats->setText(statsOf(*prop));
  }
  if(several) {
    // how many of each kind
    std::vector<std::pair<QString, int>> kinds;
    for(const uint32_t id : ids)
      if(const doc::Prop* p = scene.find(id)) {
        const QString kind  = kindLabel(*p).toLower();
        const auto    found = std::ranges::find(kinds, kind, &std::pair<QString, int>::first);
        if(found == kinds.end())
          kinds.emplace_back(kind, 1);
        else
          ++found->second;
      }
    QStringList counts;
    for(const auto& [kind, count] : kinds)
      counts << tr("%1 %2").arg(count).arg(kind);
    m_summary->setText(tr("<b>%1 chosen</b>: %2").arg(ids.size()).arg(counts.join(QStringLiteral(", "))));
    const bool allShown = std::ranges::all_of(ids, [&](uint32_t id) { return scene.find(id) && scene.find(id)->shown; });
    m_allShown->setText(allShown ? tr("Hide") : tr("Show"));
    const doc::Prop* first = scene.find(ids.front());
    const bool       same  = first && std::ranges::all_of(ids, [&](uint32_t id) {
                        return scene.find(id) && scene.find(id)->parent == first->parent;
                             });
    fillParents(m_allParent, ids, same ? std::optional(first->parent) : std::nullopt);
    // each of them by name, in the list's order, a click away from being the one chosen
    Offered members;
    for(const uint32_t id : ids)
      if(const doc::Prop* p = scene.find(id))
        members.emplace_back(QString::fromStdString(p->name), id);
    bool listed = m_members->count() == int(members.size());
    for(int i = 0; listed && i < m_members->count(); ++i)
      listed = m_members->item(i)->text() == members[size_t(i)].first
               && m_members->item(i)->data(PropTree::kIdRole).toUInt() == members[size_t(i)].second;
    if(!listed) {
      m_members->clear();
      for(const auto& [name, id] : members) {
        auto* item = new QListWidgetItem(name, m_members);
        item->setData(PropTree::kIdRole, id);
        item->setToolTip(tr("Choose %1 alone").arg(name));
      }
    }
  }
  m_controls.refresh();
}

}  // namespace fv::app
