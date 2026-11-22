#include "app/material_panel.hpp"

#include "app/library_images.hpp"
#include "app/section.hpp"
#include "app/thumbnails.hpp"
#include "engine/core/parallel.hpp"
#include "engine/io/image_decode.hpp"
#include "engine/scene/color.hpp"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QStandardItemModel>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <format>
#include <set>

namespace fv::app {

namespace {
namespace edit = scene::edit;
using Slot     = session::Session::PresetSlot;

constexpr int      kTrackSteps = 1000;  // a slider's positions, end to end
constexpr int      kThumbnail  = 48;    // px, a map's picture
constexpr size_t   kRgbaBytes  = 4;     // an RGBA8 texel's
constexpr QSize    kSwatch{28, 14};     // px, a colour button's swatch
constexpr QSize    kMetalSwatch{8, 8};  // px, a named metal's chip
constexpr int      kLookColumns  = 3;   // the looks' grid, as the old app's
constexpr int      kMetalColumns = 4;
constexpr int      kNoSurface    = -1;  // the list's "Choose a surface" row's
constexpr int      kHexDigits    = 6;
constexpr int      kHexBase      = 16;
constexpr uint32_t kOpaque       = 0xff000000;  // QRgb's alpha
constexpr int      kSections     = 5;           // ValueSection's
constexpr char     kResetMark[]  = "↺";         // a row's way back to the surface's own
constexpr char     kEditedMark[] = " •";        // a surface with edits, in the list
// what a layered image's type says (its manifest's "Preset/Layered-Image", its own "preset_layered_image")
constexpr std::string_view kLayeredType = "layered";

// A slider's range: a value's place on its track, and the value at a place, to its step
struct Track {
  double min = 0.0, max = 1.0, step = 0.01;
};
int trackOf(const Track& t, double value) {
  return int(std::lround(std::clamp((value - t.min) / (t.max - t.min), 0.0, 1.0) * kTrackSteps));
}
double valueAt(const Track& t, int place) {
  const double value = t.min + (t.max - t.min) * double(place) / kTrackSteps;
  return std::clamp(t.min + std::round((value - t.min) / t.step) * t.step, t.min, t.max);
}

QString text(std::string_view utf8) {
  return QString::fromUtf8(utf8.data(), qsizetype(utf8.size()));
}
QColor qcolorOf(const glm::vec3& linear) {
  return QColor::fromRgb(QRgb(kOpaque | scene::srgbFromLinear(linear)));
}
glm::vec3 linearOf(const QColor& color) {
  return scene::linearFromSrgb(uint32_t(color.rgb()) & ~kOpaque);
}
QPixmap swatch(const QColor& color, QSize size) {
  QPixmap pixmap(size);
  pixmap.fill(color);
  return pixmap;
}

// A library path's file name without its folders or extension, as a choice is named
QString stemOf(const std::string& file) {
  const std::filesystem::path path(std::u8string(file.begin(), file.end()));
  return QString::fromStdWString(path.stem().wstring());
}
QString fileNameOf(const std::string& file) {
  const std::filesystem::path path(std::u8string(file.begin(), file.end()));
  return QString::fromStdWString(path.filename().wstring());
}

// A choice from the Library as the tab names it: none ever chosen, its own, or the preset's name
QString choiceText(const std::optional<std::string>& choice, const QString& never, const QString& own) {
  if(!choice)
    return never;
  return choice->empty() ? own : stemOf(*choice);
}

void setBold(QLabel* label, bool bold) {
  QFont font = label->font();
  font.setBold(bold);
  label->setFont(font);
}

// What a map slot of a DAZ surface is: its edit, its label, what it does, and the path it has now
struct MapSlot {
  std::string_view key;
  const char*      label;
  const char*      tip;
  std::string scene::SurfaceMaps::* path;
};
const MapSlot kMapSlots[] = {
    {edit::kBaseMap, "Base colour", "The colour and pattern", &scene::SurfaceMaps::base},
    {edit::kOpacityMap, "Cutout", "Where the surface is there (white) and where it is cut away (black): lace, mesh, frayed edges",
     &scene::SurfaceMaps::opacity},
    {edit::kNormalMap, "Normal", "Fine relief as a tangent-space normal map", &scene::SurfaceMaps::normal},
    {edit::kBumpMap, "Bump", "Fine relief as a height map: lighter is raised (not drawn yet)", &scene::SurfaceMaps::bump},
    {edit::kRoughnessMap, "Roughness", "Where the surface is matte (white) and where it shines (black) (not drawn yet)",
     &scene::SurfaceMaps::roughness},
};

// The figure's own surfaces of its eyes, and of its skin (as the session's choices reach them)
bool isEye(const scene::SurfaceFacts& facts) {
  return facts.kind == scene::SurfaceKind::Eye || facts.kind == scene::SurfaceKind::Cornea;
}
std::vector<uint32_t> partOf(const doc::Prop& prop, bool eyes) {
  std::vector<uint32_t>                      out;
  const std::span<const scene::SurfaceFacts> facts = doc::surfacesOf(prop);
  for(size_t m = 0; m < facts.size(); ++m)
    if(facts[m].body && isEye(facts[m]) == eyes)
      out.push_back(uint32_t(m));
  return out;
}

// What shows through a surface, and the light it gives off, as the old app opened their sections for
bool seesThrough(std::span<const SurfaceView> surfaces) {
  if(surfaces.empty())
    return false;
  const scene::Material& m = *surfaces.front().material;
  return m.baseColor.w < 1.0f || m.alpha != scene::Material::Alpha::Opaque || isEdited(surfaces, edit::kOpacity)
         || isEdited(surfaces, edit::kAlphaMode);
}
bool givesLight(std::span<const SurfaceView> surfaces) {
  return !surfaces.empty() && (surfaces.front().material->emits() || isEdited(surfaces, edit::kEmissive));
}
}  // namespace

MaterialPanel::MaterialPanel(session::Session& session, OpenLibrary openLibrary, std::vector<std::filesystem::path> libraries, QWidget* parent)
    : QWidget(parent)
    , m_session(session)
    , m_openLibrary(std::move(openLibrary))
    , m_libraries(std::move(libraries)) {
  m_mapPictures = new Thumbnails(this);
  connect(m_mapPictures, &Thumbnails::ready, this, [this] { refreshValues(); });
  m_copier.post([] { core::lowerThisThreadsPriority(); });  // a copy yields to the frames and the UI
  auto* column = new QVBoxLayout(this);
  column->setContentsMargins(0, 0, 0, 0);

  auto* material = new Section(tr("Material"), QStringLiteral("material.surface"));
  column->addWidget(material);
  QFormLayout* form = material->form();
  m_empty           = new QLabel;
  m_empty->setWordWrap(true);
  form->addRow(m_empty);
  m_surfaces = new QComboBox;
  m_surfaces->setToolTip(tr("The surface the values below are of; or click one in the viewport"));
  m_surfaces->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  form->addRow(m_surfaces);
  connect(m_surfaces, &QComboBox::activated, this, [this](int row) {
    const int material = m_surfaces->itemData(row).toInt();
    m_material         = material == kNoSurface ? std::nullopt : std::optional(uint32_t(material));
    m_group            = false;
    m_given.clear();
    refresh();
  });
  m_hint = new QLabel;
  m_hint->setWordWrap(true);
  form->addRow(m_hint);
  m_scope     = new QWidget;
  auto* scope = new QHBoxLayout(m_scope);
  scope->setContentsMargins(0, 0, 0, 0);
  m_one = new QPushButton(tr("This surface"));
  m_all = new QPushButton;
  for(QPushButton* button : {m_one, m_all}) {
    button->setCheckable(true);
    scope->addWidget(button, 1);
  }
  form->addRow(m_scope);
  connect(m_one, &QPushButton::clicked, this, [this] {
    m_group = false;
    refresh();
  });
  connect(m_all, &QPushButton::clicked, this, [this] {
    m_group = true;
    refresh();
  });
  m_resetAll = new QPushButton(tr("Reset all"));
  m_resetAll->setToolTip(tr("Every surface of it as it came (Undo brings the edits back)"));
  form->addRow(m_resetAll);
  connect(m_resetAll, &QPushButton::clicked, this, [this] { m_session.resetMaterials(m_prop); });
  m_busy = new QLabel;
  m_busy->setWordWrap(true);
  form->addRow(m_busy);
  m_message = new QLabel;
  m_message->setWordWrap(true);
  m_message->setStyleSheet(QStringLiteral("color: palette(link)"));
  form->addRow(m_message);

  m_choices = new Section(tr("Figure"), QStringLiteral("material.figure"));
  column->addWidget(m_choices);
  const std::array<QString, kSections> titles = {tr("Surface"), tr("Highlights"), tr("Opacity"), tr("Glow"), tr("Maps")};
  const std::array<const char*, kSections> ids = {"material.values", "material.highlights", "material.opacity",
                                                  "material.glow", "material.maps"};
  // what shows through and the light given off are folded until wanted, as the old app had them
  const std::array<bool, kSections> open = {true, true, false, false, true};
  for(int s = 0; s < kSections; ++s) {
    m_sections[size_t(s)] = new Section(titles[size_t(s)], QString::fromLatin1(ids[size_t(s)]), open[size_t(s)]);
    column->addWidget(m_sections[size_t(s)]);
  }
  column->addStretch();
  refresh();
}

MaterialPanel::Shown MaterialPanel::shown() const {
  Shown out;
  out.prop = m_session.document().scene->find(m_prop);
  if(!out.prop || !out.prop->model || !m_material || *m_material >= out.prop->model->materials.size())
    return out;
  out.indices = m_group ? groupOf(*out.prop, *m_material) : std::vector<uint32_t>{*m_material};
  // the one picked first: its values are those shown
  std::erase(out.indices, *m_material);
  out.indices.insert(out.indices.begin(), *m_material);
  const auto materials = doc::materialsOf(*out.prop);
  const auto facts     = doc::surfacesOf(*out.prop);
  for(const uint32_t m : out.indices)
    out.targets.push_back({.material = &materials[m],
                           .edits    = &doc::editsOf(*out.prop, m),
                           .facts    = m < facts.size() ? &facts[m] : nullptr,
                           .daz      = out.prop->kind == doc::Prop::Kind::Daz});
  return out;
}

std::vector<uint32_t> MaterialPanel::groupOf(const doc::Prop& prop, uint32_t material) const {
  // the group the Wardrobe tab handed over with the surface (a worn item's), until another is picked
  if(std::ranges::contains(m_given, material)
     && std::ranges::all_of(m_given, [&](uint32_t m) { return prop.model && m < prop.model->materials.size(); }))
    return m_given;
  const scene::Model&                        model = *prop.model;
  const std::span<const scene::SurfaceFacts> facts = doc::surfacesOf(prop);
  std::vector<uint32_t>                      out;
  // one kind of a figure's own: all of its skin, its eyes, its nails
  if(material < facts.size() && facts[material].body && facts[material].kind != scene::SurfaceKind::Other) {
    for(size_t m = 0; m < facts.size(); ++m)
      if(facts[m].body && facts[m].kind == facts[material].kind)
        out.push_back(uint32_t(m));
    return out;
  }
  // else those placed where it is: a prop's on its meshes
  std::set<uint32_t> nodes;
  for(const scene::NodePlacement& placement : model.placements)
    if(model.parts[placement.part].material == material)
      nodes.insert(placement.node);
  std::set<uint32_t> found;
  for(const scene::NodePlacement& placement : model.placements)
    if(nodes.contains(placement.node)) {
      const uint32_t m = model.parts[placement.part].material;
      if(m >= facts.size() || facts[m].kind == scene::SurfaceKind::Other)
        found.insert(m);
    }
  return {found.begin(), found.end()};
}

void MaterialPanel::refresh() {
  const doc::Scene& scene    = *m_session.document().scene;
  const uint32_t    selected = m_session.selected();
  const doc::Prop*  prop     = scene.find(selected);
  if(selected != m_prop) {
    m_prop = selected;
    m_material.reset();
    m_group = false;
    m_given.clear();
    m_asking.reset();
    m_message->clear();
  }
  // a click picks the surface it met
  if(m_session.pickCount() != m_picksSeen) {
    m_picksSeen = m_session.pickCount();
    if(const auto part = m_session.selectedPart(); part && prop && prop->model && *part < prop->model->parts.size()) {
      m_material = prop->model->parts[*part].material;
      m_group    = false;
      m_given.clear();
    }
  }
  if(m_material && (!prop || !prop->model || *m_material >= prop->model->materials.size()))
    m_material.reset();
  fillSurfaceList(prop && prop->model ? prop : nullptr);
  // built again once the event that changed what it shows is done: a row's own button or slider may
  // be what changed it, and isn't deleted under itself
  if(std::string key = layoutKey(shown()); key != m_layout) {
    m_layout = std::move(key);
    if(!std::exchange(m_rebuildPending, true))
      QMetaObject::invokeMethod(
          this,
          [this] {
            m_rebuildPending = false;
            rebuild(shown());
            refreshValues();
          },
          Qt::QueuedConnection);
  }
  refreshValues();
}

std::string MaterialPanel::layoutKey(const Shown& now) const {
  std::string key = std::format("{} {} {}", m_prop, m_material ? int64_t(*m_material) : -1, m_group);
  if(now.prop && now.prop->materials)
    for(const auto& [k, shader] : now.prop->materials->choices.shaders)
      key += k + shader.rel + std::to_string(shader.options.size());
  if(now.prop && now.prop->materials) {
    const scene::MaterialChoices& c = now.prop->materials->choices;
    key += std::format("|{}|{}|{}|{}", c.skin.value_or("~"), c.eyes.value_or("~"), c.makeup.value_or("~"), c.presets.size());
    for(const std::string& p : c.presets)
      key += p;
    for(const std::string& p : c.presetsOver)
      key += p;
    for(const auto& t : c.tattoos)
      key += std::format("{}{}", t.rel, t.on);
  }
  if(m_asking)
    key += std::format("asking{}", int(*m_asking));
  if(now.targets.empty())
    return key;
  const SurfaceView& first = now.targets.front();
  if(first.facts) {
    const scene::SurfaceMaps& maps = first.facts->maps;
    key += std::format("|{}|{}|{}|{}|{}", maps.base, maps.opacity, maps.normal, maps.bump, maps.roughness);
    for(const scene::SurfaceTexture& texture : first.facts->textures)
      key += '|' + texture.path;
  }
  for(const scene::TextureRef* texture : first.material->textures())
    key += texture->image ? std::to_string(*texture->image) : std::string("-");
  for(const MapSlot& slot : kMapSlots)
    key += first.edits->has(slot.key) ? "e" : "o";
  return key;
}

void MaterialPanel::fillSurfaceList(const doc::Prop* prop) {
  std::string listed    = prop ? std::to_string(prop->id) : std::string();
  const auto  materials = prop ? doc::materialsOf(*prop) : std::span<const scene::Material>();
  const auto  facts     = prop ? doc::surfacesOf(*prop) : std::span<const scene::SurfaceFacts>();
  for(size_t m = 0; m < materials.size(); ++m)
    listed += std::format("|{}{}", materials[m].name, doc::editsOf(*prop, uint32_t(m)).empty() ? "" : "*");
  if(listed != m_listed) {
    m_listed = std::move(listed);
    const QSignalBlocker quiet(m_surfaces);
    m_surfaces->clear();
    m_surfaces->addItem(tr("Choose a surface…"), kNoSurface);
    // by what they are of (a figure's items), each group's heading a row that can't be chosen
    std::vector<std::string> groups;
    for(size_t m = 0; m < facts.size(); ++m)
      if(!std::ranges::contains(groups, facts[m].group))
        groups.push_back(facts[m].group);
    const auto add = [&](size_t m) {
      const QString label = text(surfaceLabel(materials[m].name))
                            + (doc::editsOf(*prop, uint32_t(m)).empty() ? QString() : text(kEditedMark));
      m_surfaces->addItem(label, int(m));
    };
    if(groups.size() > 1)
      for(const std::string& group : groups) {
        m_surfaces->addItem(text(group.empty() ? std::string_view("Other") : std::string_view(group)), kNoSurface);
        if(auto* model = qobject_cast<QStandardItemModel*>(m_surfaces->model())) {
          QStandardItem* heading = model->item(m_surfaces->count() - 1);
          heading->setFlags(heading->flags() & ~(Qt::ItemIsSelectable | Qt::ItemIsEnabled));
          QFont bold = heading->font();
          bold.setBold(true);
          heading->setFont(bold);
        }
        for(size_t m = 0; m < facts.size(); ++m)
          if(facts[m].group == group)
            add(m);
      }
    else
      for(size_t m = 0; m < materials.size(); ++m)
        add(m);
  }
  const QSignalBlocker quiet(m_surfaces);
  m_surfaces->setCurrentIndex(std::max(0, m_surfaces->findData(m_material ? int(*m_material) : kNoSurface)));
}

void MaterialPanel::rebuild(const Shown& now) {
  m_refresh.clear();
  buildChoices(now);
  for(int s = 0; s < kSections; ++s) {
    delete m_bodies[size_t(s)];
    m_bodies[size_t(s)] = new QWidget;
    auto* form          = new QFormLayout(m_bodies[size_t(s)]);
    form->setContentsMargins(0, 0, 0, 0);
    m_sections[size_t(s)]->form()->addRow(m_bodies[size_t(s)]);
    m_fixedRows[size_t(s)] = 0;
    if(!now.targets.empty()) {
      if(ValueSection(s) == ValueSection::Surface)
        buildLooks(now, form);
      if(ValueSection(s) == ValueSection::Maps)
        buildMaps(now, form);
      m_fixedRows[size_t(s)] = form->rowCount();
      buildValues(now, ValueSection(s), form);
    }
  }
}

void MaterialPanel::refreshValues() {
  const Shown      now      = shown();
  const doc::Prop* prop     = now.prop;
  const bool       surfaces = prop && prop->model && !prop->model->materials.empty();
  if(!prop)
    m_empty->setText(tr("No figure or model selected.\nSelect one in the Scene tab, or click it in the viewport."));
  else if(!prop->model)
    m_empty->setText(prop->kind == doc::Prop::Kind::Daz || prop->kind == doc::Prop::Kind::Model ?
                         tr("%1 isn't read: it has no surfaces to show.").arg(text(prop->name)) :
                         tr("%1 has no surfaces to edit.").arg(text(prop->name)));
  else if(!surfaces)
    m_empty->setText(tr("%1 has no surfaces to edit.").arg(text(prop->name)));
  m_empty->setVisible(!surfaces);
  m_surfaces->setVisible(surfaces);
  m_hint->setVisible(surfaces);
  if(surfaces && now.targets.empty())
    m_hint->setText(tr("Or click %1 in the viewport: the surface under the pointer is picked.").arg(text(prop->name)));
  else if(!now.targets.empty()) {
    const SurfaceView& first = now.targets.front();
    const QString      kind  = text(kindLabel(first.kind()));
    m_hint->setText(first.facts && !first.facts->shader.empty() ? tr("%1 · %2").arg(kind, text(first.facts->shader)) :
                                                                  tr("%1 · glTF").arg(kind));
  }
  // the picked surface alone, or every surface of its kind
  const std::vector<uint32_t> group = prop && prop->model && m_material ? groupOf(*prop, *m_material) : std::vector<uint32_t>{};
  m_scope->setVisible(group.size() > 1);
  if(group.size() > 1) {
    const SurfaceView first = now.targets.empty() ? SurfaceView{} : now.targets.front();
    const QString     kind  = first.material && first.kind() != scene::SurfaceKind::Other ?
                                  text(kindLabel(first.kind())).toLower() + ' ' :
                                  QString();
    m_all->setText(!m_givenName.empty() && std::ranges::contains(m_given, *m_material) ?
                       tr("All %1 surfaces of %2").arg(group.size()).arg(text(m_givenName)) :
                       tr("All %1 %2surfaces").arg(group.size()).arg(kind));
    QStringList names;
    for(const uint32_t m : group)
      names << text(prop->model->materials[m].name);
    m_all->setToolTip(names.join(QStringLiteral(", ")));
    m_one->setChecked(!m_group);
    m_all->setChecked(m_group);
  }
  m_resetAll->setVisible(prop && prop->materials && !prop->materials->edits.empty());
  QString busy;
  if(m_copying > 0)
    busy = tr("Reading the picture, and copying it into the content library…");
  else if(prop && m_session.restyling(prop->id))
    busy = tr("Making %1's materials again…").arg(text(prop->name));
  else if(m_asking)
    busy = tr("Open a material preset in the Library: it goes on %1. Done stops it.").arg(prop ? text(prop->name) : QString());
  m_busy->setText(busy);
  m_busy->setVisible(!busy.isEmpty());
  m_message->setVisible(!m_message->text().isEmpty());
  for(const auto& row : m_refresh)
    row();
  for(int s = 0; s < kSections; ++s)
    m_sections[size_t(s)]->setVisible(!now.targets.empty()
                                      && (m_fixedRows[size_t(s)] > 0 || !rowsOf(now.targets, ValueSection(s)).empty()));
  // what shows through it, and its glow, open where the surface has something to say there
  if(!now.targets.empty()) {
    m_sections[size_t(ValueSection::Opacity)]->setStartsOpen(seesThrough(now.targets));
    m_sections[size_t(ValueSection::Glow)]->setStartsOpen(givesLight(now.targets));
  }
}

void MaterialPanel::set(std::vector<ValueChange> values, const QString& what) {
  const Shown now = shown();
  if(!now.prop || now.indices.empty())
    return;
  const QString     of = now.indices.size() > 1 ? tr("%1 surfaces").arg(now.indices.size()) :
                                                  text(now.prop->model->materials[now.indices.front()].name);
  const std::string error =
      m_session.setMaterialValues(m_prop, now.indices, std::move(values), tr("%1 of %2").arg(what, of).toStdString());
  m_message->setText(QString::fromStdString(error));
  m_message->setVisible(!error.empty());
}

void MaterialPanel::ask(Slot slot, const QString& search) {
  m_asking = slot;
  m_layout.clear();  // the Change button shows it asks
  refresh();
  if(m_openLibrary)
    m_openLibrary(search);
}

void MaterialPanel::addChoiceRow(QFormLayout*   form,
                                 const QString& label,
                                 const QString& now,
                                 Slot           slot,
                                 const QString& search,
                                 const QString& ownLabel,
                                 bool           ownOn) {
  auto* row    = new QWidget;
  auto* layout = new QHBoxLayout(row);
  layout->setContentsMargins(0, 0, 0, 0);
  auto* name = new QLabel(now);
  name->setTextFormat(Qt::PlainText);
  name->setToolTip(now);
  layout->addWidget(name, 1);
  const bool asking = m_asking == slot;
  auto*      change = new QPushButton(asking ? tr("Done") : tr("Change…"));
  change->setToolTip(asking ? tr("Stop choosing from the Library") :
                              tr("Choose from the Library's material presets: each one opened goes on, in place of the one before"));
  layout->addWidget(change);
  connect(change, &QPushButton::clicked, this, [this, slot, search, asking] {
    if(asking) {
      m_asking.reset();
      m_layout.clear();
      refresh();
    } else
      ask(slot, search);
  });
  if(!ownLabel.isEmpty()) {
    auto* own = new QPushButton(ownLabel);
    own->setEnabled(ownOn);
    own->setToolTip(tr("As the character came: what was chosen before comes off (Undo brings it back)"));
    layout->addWidget(own);
    connect(own, &QPushButton::clicked, this, [this, slot] {
      const Shown now = shown();
      m_session.applyMaterialPreset(m_prop, {}, slot, now.indices);
    });
  }
  form->addRow(label, row);
}

void MaterialPanel::buildChoices(const Shown& now) {
  delete m_choicesBody;
  m_choicesBody = new QWidget;
  auto* form    = new QFormLayout(m_choicesBody);
  form->setContentsMargins(0, 0, 0, 0);
  m_choices->form()->addRow(m_choicesBody);
  const doc::Prop* prop = now.prop;
  if(!prop || !prop->model || prop->kind != doc::Prop::Kind::Daz) {
    m_choices->setVisible(false);
    return;
  }
  const scene::MaterialChoices choices = prop->materials ? prop->materials->choices : scene::MaterialChoices{};
  const std::span<const scene::SurfaceFacts> facts = doc::surfacesOf(*prop);
  using Kind                                       = scene::SurfaceKind;
  const bool hasEyes =
      std::ranges::any_of(facts, [](const auto& f) { return f.body && (f.kind == Kind::Eye || f.kind == Kind::Cornea); });
  const bool hasSkin = std::ranges::any_of(facts, [](const auto& f) { return f.body && f.kind == Kind::Skin; });
  // a part never chosen that a preset set most of is that preset's, as the old app named it (its
  // eyesPreset, skinPreset); the character's own takes it off that part alone
  const std::string eyesPreset = choices.eyes ? std::string() : presetOfPart(*prop, partOf(*prop, true));
  const std::string skinPreset = choices.skin ? std::string() : presetOfPart(*prop, partOf(*prop, false));
  if(hasEyes)
    addChoiceRow(form, tr("Eyes"),
                 eyesPreset.empty() ? choiceText(choices.eyes, tr("As the character came"), tr("Character's own")) : stemOf(eyesPreset),
                 Slot::Eyes, tr("eyes"), tr("Character's own"), (choices.eyes && !choices.eyes->empty()) || !eyesPreset.empty());
  if(hasSkin) {
    addChoiceRow(form, tr("Skin"),
                 skinPreset.empty() ? choiceText(choices.skin, tr("As the character came"), tr("Character's own")) : stemOf(skinPreset),
                 Slot::Skin, tr("skin"), tr("Character's own"), (choices.skin && !choices.skin->empty()) || !skinPreset.empty());
    addChoiceRow(form, tr("Makeup"), choiceText(choices.makeup, tr("As the skin came"), tr("Skin's own")), Slot::Makeup,
                 tr("makeup"), tr("Skin's own"), choices.makeup && !choices.makeup->empty());
    // the tattoos on the skin, bottom up, each shown or hidden or taken off
    for(const scene::MaterialChoices::Tattoo& tattoo : choices.tattoos) {
      auto* row    = new QWidget;
      auto* layout = new QHBoxLayout(row);
      layout->setContentsMargins(0, 0, 0, 0);
      auto* shown = new QCheckBox(stemOf(tattoo.rel));
      shown->setChecked(tattoo.on);
      shown->setToolTip(tr("Shown or hidden"));
      auto* remove = new QToolButton;
      remove->setText(QStringLiteral("✕"));
      remove->setToolTip(tr("Remove (Undo brings it back)"));
      layout->addWidget(shown, 1);
      layout->addWidget(remove);
      connect(shown, &QCheckBox::clicked, this,
              [this, rel = tattoo.rel](bool on) { m_session.setTattoo(m_prop, rel, on); });
      connect(remove, &QToolButton::clicked, this,
              [this, rel = tattoo.rel] { m_session.setTattoo(m_prop, rel, false, true); });
      form->addRow(tr("Tattoo"), row);
    }
    if(choices.tattoos.size() > 1) {
      auto* removeAll = new QPushButton(tr("Remove all"));
      removeAll->setToolTip(tr("Every tattoo off, as one step (Undo brings them back)"));
      connect(removeAll, &QPushButton::clicked, this, [this] { m_session.setTattoo(m_prop, {}, false, true); });
      form->addRow(removeAll);
    }
    auto* add = new QPushButton(m_asking == Slot::Tattoo ? tr("Done adding tattoos") : tr("Add a tattoo…"));
    add->setToolTip(tr("The Library's tattoos (layered images): each one opened goes on top of these"));
    connect(add, &QPushButton::clicked, this, [this] {
      if(m_asking == Slot::Tattoo) {
        m_asking.reset();
        m_layout.clear();
        refresh();
      } else
        ask(Slot::Tattoo, tr("tattoo"));
    });
    form->addRow(add);
  }
  // the presets opened onto it, and those laid over its skin and eyes, each to take off
  for(const std::vector<std::string>* list : {&choices.presets, &choices.presetsOver})
    for(const std::string& preset : *list) {
      auto* row    = new QWidget;
      auto* layout = new QHBoxLayout(row);
      layout->setContentsMargins(0, 0, 0, 0);
      auto* name = new QLabel(stemOf(preset));
      name->setToolTip(QString::fromStdString(preset));
      auto* remove = new QToolButton;
      remove->setText(QStringLiteral("✕"));
      remove->setToolTip(tr("Take it off (Undo puts it back)"));
      layout->addWidget(name, 1);
      layout->addWidget(remove);
      connect(remove, &QToolButton::clicked, this, [this, preset] { m_session.removeMaterialPreset(m_prop, preset); });
      form->addRow(list == &choices.presets ? tr("Preset") : tr("Over them"), row);
    }
  // the picked surface's shader, when it is made of stuff
  if(!now.targets.empty() && now.targets.front().kind() == Kind::Other
     && !(now.targets.front().facts && now.targets.front().facts->strands)) {
    const std::vector<std::string> keys = scene::materialKeys(prop->model->materials);
    const std::string&             key  = keys[now.indices.front()];
    const auto found = std::ranges::find(choices.shaders, key, [](const auto& s) { return s.first; });
    QString    on    = tr("As it came");
    if(found != choices.shaders.end()) {
      on = found->second.rel.empty() ? tr("As it came") : stemOf(found->second.rel);
      for(const std::string& option : found->second.options)
        on += QStringLiteral(" + ") + stemOf(option);
    }
    addChoiceRow(form, tr("Shader"), on, Slot::Shader, tr("shader"), tr("As it came"), found != choices.shaders.end());
  }
  m_choices->setVisible(form->rowCount() > 0);
}

void MaterialPanel::buildLooks(const Shown& now, QFormLayout* form) {
  const SurfaceView& first = now.targets.front();
  if(first.kind() != scene::SurfaceKind::Other || (first.facts && first.facts->strands))
    return;  // looks are for what is made of stuff: props and garments, not skin, eyes or hair
  auto* grid  = new QWidget;
  auto* cells = new QGridLayout(grid);
  cells->setContentsMargins(0, 0, 0, 0);
  int at = 0;
  for(const Look& look : looks()) {
    auto* button = new QPushButton(text(look.label));
    button->setCheckable(true);
    button->setToolTip(text(look.tip));
    cells->addWidget(button, at / kLookColumns, at % kLookColumns);
    ++at;
    connect(button, &QPushButton::clicked, this,
            [this, &look] { set(lookValues(look), tr("Look %1").arg(text(look.label))); });
    m_refresh.push_back([this, button, key = look.key] {
      const Shown          now = shown();
      const QSignalBlocker quiet(button);
      button->setChecked(!now.targets.empty() && lookOf(now.targets.front()) == key);
    });
  }
  form->addRow(grid);
  // the named metals, with a metal's look or while one is on
  auto* metals = new QWidget;
  auto* chips  = new QGridLayout(metals);
  chips->setContentsMargins(0, 0, 0, 0);
  at = 0;
  for(const MetalChoice& metal : metalChoices()) {
    auto* button = new QPushButton(text(metal.label));
    button->setCheckable(true);
    button->setIcon(swatch(QColor::fromRgb(QRgb(kOpaque | metal.swatch)), kMetalSwatch));
    chips->addWidget(button, at / kMetalColumns, at % kMetalColumns);
    ++at;
    connect(button, &QPushButton::clicked, this, [this, &metal] {
      const Shown now = shown();
      const bool  on  = !now.targets.empty() && metalOf(now.targets.front()) == metal.key;
      set(metalValues(on ? nullptr : &metal), on ? tr("Plain metal") : text(metal.label));
    });
    m_refresh.push_back([this, button, &metal] {
      const Shown          now = shown();
      const bool           on  = !now.targets.empty() && metalOf(now.targets.front()) == metal.key;
      const QSignalBlocker quiet(button);
      button->setChecked(on);
      button->setToolTip(text(metal.tip)
                         + (on ? tr(". Click again for the plain metal of the base colour") :
                                 tr(". A colour map keeps its own colour")));
    });
  }
  form->addRow(metals);
  m_refresh.push_back([this, metals] {
    const Shown now = shown();
    if(now.targets.empty())
      return;
    const auto look = lookOf(now.targets.front());
    metals->setVisible((look && isMetalLook(*look)) || metalOf(now.targets.front()));
  });
  // the values below back to the surface's own; its maps, tiling, fabric, tint and shader stay
  auto* reset = new QPushButton(tr("Reset"));
  reset->setToolTip(tr("The values below back to the surface's own. Its maps, tiling, fabric and tint stay"));
  connect(reset, &QPushButton::clicked, this, [this] { set(valuesReset(), tr("Reset")); });
  form->addRow(reset);
  m_refresh.push_back([this, reset] {
    const Shown now    = shown();
    bool        edited = false;
    for(const ValueChange& change : valuesReset())
      edited = edited || isEdited(now.targets, change.first);
    reset->setVisible(edited);
  });
}

void MaterialPanel::buildValues(const Shown& now, ValueSection section, QFormLayout* form) {
  // every value of the section, each shown while it can matter (rowsOf): one that comes or goes as
  // another changes (a coat's roughness with the coat) doesn't build the rows again under a drag
  for(const ValueDef& def : valueDefs())
    if(def.section == section)
      addValueRow(form, def, now.targets.front());
}

void MaterialPanel::addValueRow(QFormLayout* form, const ValueDef& def, const SurfaceView& first) {
  auto* label = new QLabel(text(def.label));
  auto* field = new QWidget;
  auto* row   = new QHBoxLayout(field);
  row->setContentsMargins(0, 0, 0, 0);
  auto* reset = new QToolButton;
  reset->setText(text(kResetMark));
  reset->setAutoRaise(true);
  reset->setToolTip(tr("Back to the surface's own"));
  const std::string key(def.key);
  const QString     name = text(def.label);
  connect(reset, &QToolButton::clicked, this, [this, key, name] { set({{key, std::nullopt}}, tr("Reset %1").arg(name)); });
  // the label's look and every row's tooltip, the reset shown while there is something to reset
  const auto marks = [this, form, label, field, reset, &def] {
    const Shown now = shown();
    if(now.targets.empty())
      return;
    const std::vector<const ValueDef*> shownRows = rowsOf(now.targets, def.section);
    form->setRowVisible(field, std::ranges::contains(shownRows, &def));
    const bool edited = isEdited(now.targets, def.key);
    setBold(label, edited);
    QFont font = label->font();
    font.setItalic(isMixed(now.targets, def.key));
    label->setFont(font);
    reset->setVisible(edited);
    const QString tip = QString::fromStdString(tipOf(def, now.targets));
    label->setToolTip(tip);
    field->setToolTip(tip);
  };

  switch(def.control) {
    case ValueControl::Slider: {
      const scene::EditKey* limit = scene::findEditKey(def.key);
      // a surface past the usual range keeps one that reaches it, fixed for this surface: a range that
      // shrank with the value would move under the pointer
      const double top    = def.grows ? std::max(def.max, std::ceil(numberOf(first, def.key))) : def.max;
      const Track  track  = {def.min, top, def.step};
      auto*        slider = new QSlider(Qt::Horizontal);
      slider->setRange(0, kTrackSteps);
      auto* number = new QDoubleSpinBox;
      number->setRange(def.min, limit ? std::max(top, double(limit->hi)) : top);  // typed, as far as the value goes
      number->setDecimals(def.digits);
      number->setSingleStep(def.step);
      number->setKeyboardTracking(false);
      auto* unit = new QLabel(text(def.unit));
      row->addWidget(slider, 1);
      row->addWidget(number);
      row->addWidget(unit);
      connect(slider, &QSlider::valueChanged, this,
              [this, key, name, track](int place) { set({{key, scene::EditValue(float(valueAt(track, place)))}}, name); });
      connect(number, &QDoubleSpinBox::valueChanged, this,
              [this, key, name](double value) { set({{key, scene::EditValue(float(value))}}, name); });
      m_refresh.push_back([this, slider, number, unit, track, marks, &def] {
        const Shown now = shown();
        if(now.targets.empty())
          return;
        const double         value = numberOf(now.targets.front(), def.key);
        const QSignalBlocker quietSlider(slider), quietNumber(number);
        slider->setValue(trackOf(track, value));
        number->setValue(value);
        unit->setText(isFactor(now.targets.front(), def.key) ? QStringLiteral("×") : text(def.unit));
        unit->setVisible(!unit->text().isEmpty());
        marks();
      });
      break;
    }
    case ValueControl::Color: {
      auto* button = new QPushButton;
      row->addWidget(button, 1);
      connect(button, &QPushButton::clicked, this, [this, button, key, name] {
        const Shown now = shown();
        if(now.targets.empty())
          return;
        // what each surface an edit goes to has of it now, which a cancel gives back to each
        std::vector<std::vector<ValueChange>> own;
        for(const SurfaceView& target : now.targets) {
          const scene::EditValue* edited = target.edits->find(key);
          own.push_back({{key, edited ? std::optional(*edited) : std::nullopt}});
        }
        const scene::EditValue value = valueOf(now.targets.front(), key);
        const QColor start = qcolorOf(std::get_if<glm::vec3>(&value) ? std::get<glm::vec3>(value) : glm::vec3(1.0f));
        QColorDialog picker(start, button->window());
        picker.setWindowTitle(name);
        // the picture follows the picker; cancelled, each surface is as it was, and untouched nothing is a step
        bool moved = false;
        connect(&picker, &QColorDialog::currentColorChanged, &picker, [this, key, name, &moved](const QColor& color) {
          moved = true;
          set({{key, scene::EditValue(linearOf(color))}}, name);
        });
        if(picker.exec() != QDialog::Accepted && moved) {
          const std::string error = m_session.setMaterialValuesEach(m_prop, now.indices, std::move(own), name.toStdString());
          m_message->setText(QString::fromStdString(error));
          m_message->setVisible(!error.empty());
        }
      });
      m_refresh.push_back([this, button, marks, &def] {
        const Shown now = shown();
        if(now.targets.empty())
          return;
        const scene::EditValue value = valueOf(now.targets.front(), def.key);
        const QColor color = qcolorOf(std::get_if<glm::vec3>(&value) ? std::get<glm::vec3>(value) : glm::vec3(1.0f));
        button->setIcon(swatch(color, kSwatch));
        button->setIconSize(kSwatch);
        button->setText(QStringLiteral("#%1").arg(color.rgb() & ~kOpaque, kHexDigits, kHexBase, QLatin1Char('0')));
        marks();
      });
      break;
    }
    case ValueControl::Select: {
      auto* box = new QComboBox;
      if(def.key == edit::kAlphaMode) {
        box->addItem(tr("Opaque"), text(edit::kOpaque));
        box->addItem(tr("Cutout"), text(edit::kCutout));
        box->addItem(tr("Blend"), text(edit::kBlend));
      } else {
        box->addItem(tr("None"), QString());
        for(const std::string_view fabric : scene::fabrics())
          box->addItem(text(fabric), text(fabric));
      }
      row->addWidget(box, 1);
      connect(box, &QComboBox::activated, this, [this, box, key, name](int index) {
        set({{key, scene::EditValue(box->itemData(index).toString().toStdString())}}, name);
      });
      m_refresh.push_back([this, box, marks, &def] {
        const Shown now = shown();
        if(now.targets.empty())
          return;
        const scene::EditValue value  = valueOf(now.targets.front(), def.key);
        std::string            chosen = std::get_if<std::string>(&value) ? std::get<std::string>(value) : std::string();
        if(chosen == edit::kHash)
          chosen = edit::kBlend;  // the old renderer's stochastic cut, drawn as a blend
        const QSignalBlocker quiet(box);
        box->setCurrentIndex(std::max(0, box->findData(QString::fromStdString(chosen))));
        marks();
      });
      break;
    }
    case ValueControl::Switch: {
      auto* box = new QCheckBox;
      row->addWidget(box, 1);
      connect(box, &QCheckBox::clicked, this, [this, key, name](bool on) { set({{key, scene::EditValue(on)}}, name); });
      m_refresh.push_back([this, box, marks, &def] {
        const Shown now = shown();
        if(now.targets.empty())
          return;
        const QSignalBlocker quiet(box);
        box->setChecked(numberOf(now.targets.front(), def.key) > 0.0);
        marks();
      });
      break;
    }
  }
  row->addWidget(reset);
  form->addRow(label, field);
}

QPixmap MaterialPanel::thumbnailOf(const std::shared_ptr<const scene::Image>& image) {
  if(!image)
    return {};
  if(const auto found = m_thumbnails.find(image.get()); found != m_thumbnails.end() && found->second.first.lock() == image)
    return found->second.second;
  std::erase_if(m_thumbnails, [](const auto& kept) { return kept.second.first.expired(); });
  QPixmap    pixmap;
  const bool rgba = image->format == io::rgba8Format(true) || image->format == io::rgba8Format(false);
  if(rgba && !image->levels.empty()) {
    // the smallest of its levels at least the picture's size
    uint32_t width = image->width, height = image->height;
    size_t   level = 0;
    while(level + 1 < image->levels.size() && std::max(width / 2, 1u) >= uint32_t(kThumbnail)
          && std::max(height / 2, 1u) >= uint32_t(kThumbnail)) {
      width  = std::max(width / 2, 1u);
      height = std::max(height / 2, 1u);
      ++level;
    }
    const std::vector<std::byte>& texels = image->levels[level];
    if(texels.size() >= size_t(width) * height * kRgbaBytes) {
      const QImage picture(reinterpret_cast<const uchar*>(texels.data()), int(width), int(height),
                           int(width * kRgbaBytes), QImage::Format_RGBA8888);
      pixmap = QPixmap::fromImage(picture.scaled(kThumbnail, kThumbnail, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
  }
  if(pixmap.isNull()) {  // a block-compressed image (a KTX2's): its name says what it is
    pixmap = QPixmap(kThumbnail, kThumbnail);
    pixmap.fill(palette().color(QPalette::Mid));
  }
  m_thumbnails[image.get()] = {image, pixmap};
  return pixmap;
}

QPixmap MaterialPanel::thumbnailOf(const std::string& path) {
  // a file of the library (a layered image is composited, not a file); in the first content folder that
  // has it, asked of each: those that don't fail on the decoder, once
  const std::string_view rel = std::string_view(path).substr(std::min(path.find_first_not_of('/'), path.size()));
  if(rel.empty() || rel.find(':') != std::string_view::npos)
    return {};
  for(const std::filesystem::path& root : m_libraries)
    if(const QPixmap found = m_mapPictures->find(QString::fromStdWString((root / std::u8string(rel.begin(), rel.end())).wstring()),
                                                 kThumbnail, devicePixelRatioF());
       !found.isNull())
      return found;
  return {};
}

std::string MaterialPanel::presetOfPart(const doc::Prop& prop, const std::vector<uint32_t>& part) {
  const std::span<const scene::SurfaceFacts> facts = doc::surfacesOf(prop);
  std::map<std::string, size_t>              setBy;
  for(const uint32_t m : part)
    if(m < facts.size() && !facts[m].preset.empty())
      ++setBy[facts[m].preset];
  for(const auto& [preset, count] : setBy)
    if(count * 2 > part.size())  // more than half: it is the part now
      return preset;
  return {};
}

void MaterialPanel::buildMaps(const Shown& now, QFormLayout* form) {
  const SurfaceView&                                         first  = now.targets.front();
  const std::span<const std::shared_ptr<const scene::Image>> images = doc::imagesOf(*now.prop);
  const auto imageOf = [&](const scene::TextureRef& texture) -> std::shared_ptr<const scene::Image> {
    return texture.image && *texture.image < images.size() ? images[*texture.image] : nullptr;
  };
  // a row: its picture (the image drawn, else its file decoded off the UI thread), its file's name, and
  // what can be done with it
  const auto addRow = [&](const QString& label, const QString& tip, const std::shared_ptr<const scene::Image>& image,
                          const QString& file, QWidget* actions, const std::string& path = {}) {
    auto* row    = new QWidget;
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* picture = new QLabel;
    picture->setFixedSize(kThumbnail, kThumbnail);
    picture->setAlignment(Qt::AlignCenter);
    picture->setText(QStringLiteral("—"));
    if(image)
      picture->setPixmap(thumbnailOf(image));
    else if(!path.empty())
      m_refresh.push_back([this, picture, path] {
        if(const QPixmap found = thumbnailOf(path); !found.isNull())
          picture->setPixmap(found);
      });
    auto* name = new QLabel(file.isEmpty() ? tr("None") : file);
    name->setTextFormat(Qt::PlainText);
    name->setMinimumWidth(0);
    name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    name->setToolTip(file);
    layout->addWidget(picture);
    layout->addWidget(name, 1);
    if(actions)
      layout->addWidget(actions);
    auto* title = new QLabel(label);
    title->setToolTip(tip);
    form->addRow(title, row);
  };

  if(!first.daz || !first.facts) {
    // a glTF's maps are its file's: shown, not swapped (as the old app had them)
    const scene::Material& m = *first.material;
    const std::pair<const char*, const scene::TextureRef*> textures[] = {{"Base colour", &m.baseColorTexture},
                                                                         {"Metal & roughness", &m.metallicRoughnessTexture},
                                                                         {"Normal", &m.normalTexture},
                                                                         {"Specular", &m.specularTexture},
                                                                         {"Specular colour", &m.specularColorTexture},
                                                                         {"Emissive", &m.emissiveTexture}};
    for(const auto& [label, texture] : textures)
      if(const auto image = imageOf(*texture))
        addRow(tr(label), {}, image, QString::fromStdString(image->source), nullptr);
    return;
  }
  for(const MapSlot& slot : kMapSlots) {
    const std::string&                  path   = first.facts->maps.*slot.path;
    const bool                          edited = first.edits->has(slot.key);
    std::shared_ptr<const scene::Image> image;
    if(slot.key == edit::kBaseMap)
      image = imageOf(first.material->baseColorTexture);
    else if(slot.key == edit::kNormalMap)
      image = imageOf(first.material->normalTexture);
    auto* actions = new QWidget;
    auto* buttons = new QHBoxLayout(actions);
    buttons->setContentsMargins(0, 0, 0, 0);
    auto* swap = new QToolButton;
    swap->setText(tr("Swap…"));
    swap->setToolTip(tr("Another image for this map: one in the content library, or one copied into it"));
    buttons->addWidget(swap);
    const std::string key(slot.key);
    connect(swap, &QToolButton::clicked, this, [this, key] { swapMap(key); });
    if(!path.empty()) {
      auto* remove = new QToolButton;
      remove->setText(QStringLiteral("✕"));
      remove->setToolTip(tr("No map in this slot"));
      buttons->addWidget(remove);
      connect(remove, &QToolButton::clicked, this,
              [this, key] { set({{key, scene::EditValue(std::string())}}, tr("Remove the map")); });
    }
    if(edited) {
      auto* restore = new QToolButton;
      restore->setText(text(kResetMark));
      restore->setToolTip(tr("Back to the surface's own map"));
      buttons->addWidget(restore);
      connect(restore, &QToolButton::clicked, this, [this, key] { set({{key, std::nullopt}}, tr("Restore the map")); });
    }
    const QString file = path.empty() ? (edited ? tr("Removed") : QString()) : fileNameOf(path);
    addRow(tr(slot.label), tr(slot.tip), image, file, actions, path);
  }
  if(const auto emissive = imageOf(first.material->emissiveTexture))
    addRow(tr("Emissive"), {}, emissive, fileNameOf(emissive->source), nullptr);
  // every map its channels read, as the old Textures list had them: translucency, detail, a top coat...
  if(!first.facts->textures.empty()) {
    auto* heading = new QLabel(tr("Every map (%1)").arg(first.facts->textures.size()));
    setBold(heading, true);
    form->addRow(heading);
    for(const scene::SurfaceTexture& texture : first.facts->textures) {
      auto* name = new QLabel(fileNameOf(texture.path));
      name->setTextFormat(Qt::PlainText);
      name->setToolTip(QString::fromStdString(texture.path));
      name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
      auto* channel = new QLabel(text(texture.channel));
      channel->setTextFormat(Qt::PlainText);
      form->addRow(channel, name);
    }
  }
}

void MaterialPanel::swapMap(std::string_view key) {
  const QString start =
      m_libraries.empty() ? QString() : QString::fromStdWString((m_libraries.front() / "Runtime" / "Textures").wstring());
  QStringList patterns;
  for(const char* extension : kImageExtensions)
    patterns << QStringLiteral("*.%1").arg(QLatin1String(extension));
  const QString path = QFileDialog::getOpenFileName(this, tr("Swap the map"), start, tr("Images (%1)").arg(patterns.join(' ')));
  if(path.isEmpty())
    return;
  // the surfaces it goes on are those of now; read, checked and copied into the library off the UI thread
  const Shown now = shown();
  if(!now.prop || now.indices.empty())
    return;
  const QString     of    = now.indices.size() > 1 ? tr("%1 surfaces").arg(now.indices.size()) :
                                                     text(now.prop->model->materials[now.indices.front()].name);
  const std::string label = tr("Swap the map of %1").arg(of).toStdString();
  ++m_copying;
  refreshValues();
  m_copier.post([this, file = std::filesystem::path(path.toStdWString()), roots = m_libraries, prop = m_prop,
                 materials = now.indices, key = std::string(key), label] {
    auto rel = libraryImage(file, roots);
    QMetaObject::invokeMethod(
        this,
        [this, rel = std::move(rel), prop, materials, key, label]() mutable {
          --m_copying;
          const std::string error =
              rel ? m_session.setMaterialValues(prop, materials, {{key, scene::EditValue(*rel)}}, label) : rel.error();
          m_message->setText(QString::fromStdString(error));
          m_message->setVisible(!error.empty());
          refreshValues();
        },
        Qt::QueuedConnection);
  });
}

void MaterialPanel::pick(uint32_t material, std::vector<uint32_t> group, std::string groupName) {
  refresh();  // the prop selected, before its surface
  m_material  = material;
  m_group     = group.size() > 1;
  m_given     = std::move(group);
  m_givenName = std::move(groupName);
  m_layout.clear();
  refresh();
}

QString MaterialPanel::putOn(const std::string& file, const std::string& type) {
  const doc::Prop* prop = m_session.document().scene->find(m_session.selected());
  if(!prop || prop->kind != doc::Prop::Kind::Daz || !prop->model)
    return tr("Select a DAZ figure first: %1 goes on one").arg(stemOf(file));
  std::string kind = type;
  std::ranges::transform(kind, kind.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  const Shown now  = shown();
  Slot        slot = Slot::Auto;
  // the part a Change button asked for; else the part its name says, as the old Library sent eyes,
  // makeup, tattoos and shaders each to theirs; else where it lands
  if(m_asking)
    slot = *m_asking;
  else
    switch(presetPartOf(file, type)) {
      case PresetPart::Shader:
        if(now.indices.empty())
          return tr("Click a surface of %1 in the viewport first: a shader goes on the surface picked").arg(text(prop->name));
        slot = Slot::Shader;
        break;
      case PresetPart::Tattoo:
        slot = Slot::Layered;  // a tattoo where it reaches the skin (a "Tattoo Shirt" is a shirt's)
        break;
      case PresetPart::Makeup:
        slot = Slot::Makeup;
        break;
      case PresetPart::Eyes:
        slot = Slot::Eyes;
        break;
      case PresetPart::Any:
        slot = kind.contains(kLayeredType) ? Slot::Layered : Slot::Auto;
        break;
    }
  m_session.applyMaterialPreset(prop->id, file, slot, now.indices);
  return tr("Putting %1 on %2…").arg(stemOf(file), text(prop->name));
}

}  // namespace fv::app
