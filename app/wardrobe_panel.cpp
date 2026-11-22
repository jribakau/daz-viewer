#include "app/wardrobe_panel.hpp"

#include "app/library_images.hpp"
#include "app/morph_list.hpp"
#include "app/section.hpp"
#include "app/thumbnails.hpp"
#include "engine/core/parallel.hpp"
#include "engine/daz/editable.hpp"
#include "engine/doc/materials.hpp"
#include "engine/scene/color.hpp"
#include "engine/scene/fabric.hpp"

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QListWidget>
#include <QMargins>
#include <QPixmap>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>

namespace fv::app {

namespace {
namespace edit = scene::edit;

// a colour preset's picture, a map's, a fabric's and a hair colour's swatch, logical px
constexpr int kColourPicture = 56;
constexpr int kMapPicture    = 40;
constexpr int kFabricPicture = 48;
constexpr int kSwatch        = 18;
// a fabric's tiles, and the hair colours' swatches, across the tab
constexpr int kFabricColumns = 4;
constexpr int kSwatchColumns = 6;
// the colour list's rows shown before it scrolls
constexpr int kColourRows = 2;
// the room round a colour's picture in its cell, px: its name under it; and under the list's last row
constexpr int kColourCellPad  = 22;
constexpr int kColourListFoot = kColourCellPad / 2;
// the room round a note, and round whose wardrobe it is, px
constexpr QMargins kTextMargins{8, 4, 8, 4};
// what a heading's fold is kept under (QSettings), after its title
constexpr char kShelfKey[] = "wardrobe/shelf/";
// a tint's start where none is set: a hair's brown and anything else's grey (the old app's starts)
constexpr glm::vec3 kHairTint{0.142f, 0.066f, 0.034f};
constexpr glm::vec3 kGreyTint{0.216f, 0.216f, 0.216f};
// the ranges of the tab's sliders, as the old app had them (GarmentTiling, GarmentFabric)
const Range kTiles{.min = 0.1, .max = 20.0, .step = 0.05, .decimals = 2, .unit = QStringLiteral("×"), .power = 2.0};
const Range kOffset{.min = -1.0, .max = 1.0, .step = 0.01, .decimals = 2};
const Range kTurn{.min = -180.0, .max = 180.0, .step = 1.0, .decimals = 0, .unit = QStringLiteral("°")};
const Range kFabricScale{.min = 0.1, .max = 5.0, .step = 0.05, .decimals = 2, .unit = QStringLiteral("×")};
const Range kFabricStrength{.min = 0.0, .max = 2.0, .step = 0.01, .decimals = 2};
const Range kStrength{.min = 0.0, .max = 1.0, .step = 0.01, .decimals = 2};
// an item's own dial's slider: its step and decimals (its ends are its file's)
constexpr double kDialStep     = 0.01;
constexpr int    kDialDecimals = 2;
// a map's tiling as a surface came (the edits' own), a fabric's scale and strength and a tint's strength
// where none is set
constexpr float kOwnTiles    = 1.0f;
constexpr float kOwnFabric   = 1.0f;
constexpr float kOwnStrength = 1.0f;
// the most material presets a wear offers to pick an Iray one from: a product's colours rarely number more
// (the old app's IRAY_CANDIDATES)
constexpr size_t kIrayCandidates = 40;
// tiles across and down this close are square (the old app's near)
constexpr double kSquareNear = 1e-4;
// a file's size in the units a row gives it in (the old app's bytesText), and the decimals it shows
constexpr double kKilo         = 1e3;
constexpr double kMega         = 1e6;
constexpr double kGiga         = 1e9;
constexpr int    kSizeDecimals = 1;

// A hair colour a tint offers (the old app's HAIR_SWATCHES): sRGB 0xrrggbb, and its name
struct Swatch {
  uint32_t    rgb;
  const char* name;
};
constexpr Swatch kHairSwatches[] = {
    {0x1c1714, "Black"},  {0x3b2a20, "Dark brown"},  {0x6a4a33, "Brown"},         {0x8a4a2a, "Auburn"},
    {0xb0562b, "Copper"}, {0xb58a5c, "Dark blonde"}, {0xd9b77e, "Golden blonde"}, {0xe8dcc4, "Platinum"},
    {0x9a9590, "Grey"},   {0xd9a0b8, "Pastel pink"}, {0x4f6fb0, "Blue"},          {0x6a3a7a, "Plum"},
};

// What a map slot of a DAZ surface is: its edit, its label, what it does, and the path it has now (the
// Material tab's)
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
// what tiling sets: across, down, the offsets and the turn
constexpr std::string_view kTilingKeys[] = {edit::kUvScaleU, edit::kUvScaleV, edit::kUvOffsetU, edit::kUvOffsetV, edit::kUvRotation};

QString text(std::string_view utf8) {
  return QString::fromUtf8(utf8.data(), qsizetype(utf8.size()));
}

std::string pathKey(std::string_view path) {
  std::string key(path);
  std::ranges::replace(key, '\\', '/');
  key.erase(0, key.find_first_not_of('/'));
  std::ranges::transform(key, key.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  return key;
}

// A library path's file name, its extension kept ("Shirt_D.jpg")
std::string fileNameOf(std::string_view path) {
  const size_t slash = path.find_last_of("/\\");
  return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

// A file's size as a row says it: "5.3 MB", "340.0 KB"
QString bytesText(uint64_t bytes) {
  const auto in = [&](double unit, const char* name) {
    return QStringLiteral("%1 %2").arg(double(bytes) / unit, 0, 'f', kSizeDecimals).arg(QLatin1String(name));
  };
  return double(bytes) >= kGiga ? in(kGiga, "GB") :
         double(bytes) >= kMega ? in(kMega, "MB") :
         double(bytes) >= kKilo ? in(kKilo, "KB") :
                                  QStringLiteral("%1 B").arg(bytes);
}

// A row of buttons, filling across
QWidget* buttonRow(std::initializer_list<QWidget*> buttons) {
  auto* row    = new QWidget;
  auto* layout = new QHBoxLayout(row);
  layout->setContentsMargins(0, 0, 0, 0);
  for(QWidget* button : buttons)
    layout->addWidget(button);
  layout->addStretch(1);
  return row;
}

// A note in the tab, wrapped
QLabel* note(const QString& said) {
  auto* label = new QLabel(said);
  label->setWordWrap(true);
  label->setContentsMargins(kTextMargins);
  return label;
}
}  // namespace

WardrobePanel::WardrobePanel(session::Session&                  session,
                             std::vector<std::filesystem::path> libraries,
                             OpenLibrary                        openLibrary,
                             ShowMaterial                       showMaterial,
                             QWidget*                           parent)
    : QWidget(parent)
    , m_session(session)
    , m_libraries(std::move(libraries))
    , m_openLibrary(std::move(openLibrary))
    , m_showMaterial(std::move(showMaterial)) {
  // a copy, a fabric's picture, a map's header, a preset read: they yield to the frames and the UI
  m_worker.post([] { core::lowerThisThreadsPriority(); });
  m_pictures = new Thumbnails(this);
  connect(m_pictures, &Thumbnails::ready, this, [this] {
    for(const auto& show : m_refresh)
      show();
  });
  auto* column = new QVBoxLayout(this);
  column->setContentsMargins(0, 0, 0, 0);
  m_who = new QLabel;
  m_who->setWordWrap(true);
  m_who->setContentsMargins(kTextMargins);
  column->addWidget(m_who);
  m_message = new QLabel;
  m_message->setWordWrap(true);
  m_message->setVisible(false);
  column->addWidget(m_message);
  auto* body = new QWidget;
  m_body     = new QVBoxLayout(body);
  m_body->setContentsMargins(0, 0, 0, 0);
  column->addWidget(body);
  column->addStretch(1);
  refresh();
}

WardrobePanel::~WardrobePanel() {
  m_worker.stop();  // before what its jobs hand back to goes
}

void WardrobePanel::setIndex(std::shared_ptr<const library::Index> index) {
  m_index = std::move(index);
  m_fileOf.clear();
  m_landing.clear();  // its products' files may be others now
  if(m_index)
    for(uint32_t f = 0; f < m_index->files.size(); ++f)
      m_fileOf.try_emplace(pathKey(m_index->files[f].path), f);
  refresh();
}

const library::File* WardrobePanel::fileOf(const std::string& path) const {
  const auto found = path.empty() ? m_fileOf.end() : m_fileOf.find(pathKey(path));
  return found == m_fileOf.end() ? nullptr : &m_index->files[found->second];
}

WardrobePanel::Now WardrobePanel::now() const {
  Now               out;
  const doc::Scene& scene = *m_session.document().scene;
  out.prop                = scene.find(m_prop);
  if(!out.prop || !out.prop->figure)
    return out;
  const daz::EditableFigure&                 figure = *out.prop->figure;
  const std::span<const scene::SurfaceFacts> facts  = doc::surfacesOf(*out.prop);
  // what the Library says each piece's file is
  const auto kindOf = [&](const std::string& asset) -> std::optional<library::Kind> {
    const library::File* file = fileOf(asset);
    return file ? std::optional(file->kind) : std::nullopt;
  };
  // what each piece is, by its file and label (a piece of the figure's own file by that file's: a "Full
  // Load" character's hair is hair, her outfit clothing), then what the Library and its strands say
  const std::u8string figurePath = out.prop->source.generic_u8string();
  const std::string   figureFile(figurePath.begin(), figurePath.end());
  for(const daz::EditableFigure::Item& item : figure.items()) {
    const bool     strands = !item.materials.empty() && std::ranges::all_of(item.materials, [&](uint32_t m) {
      return m < facts.size() && facts[m].strands;
    });
    const auto     library = kindOf(item.asset);
    const WornKind kind    = wornKindOf(item.asset.empty() ? figureFile : item.asset, item.label);
    out.pieces.push_back({.key     = item.key,
                          .label   = item.label,
                          .asset   = item.asset,
                          .shown   = !std::ranges::contains(out.prop->hiddenItems, item.key),
                          .hair    = kind == WornKind::Hair || library == library::Kind::Hair || strands,
                          .prop    = library == library::Kind::Prop,
                          .anatomy = kind == WornKind::Anatomy});
  }
  out.shelves = wornShelves(out.pieces);
  out.entry   = entryOf(out.shelves, out.pieces, m_chosen);
  // the only thing put on needs no picking
  if(!out.entry && wardrobeCount(out.shelves) == 1)
    for(const WornShelf& shelf : out.shelves)
      if(shelf.shelf != Shelf::Body)
        out.entry = &shelf.entries.front();
  if(out.entry)
    for(const size_t p : out.entry->pieces)
      for(const uint32_t m : figure.items()[p].materials)
        out.surfaces.push_back(m);
  if(!out.surfaces.empty()) {
    if(m_all)
      out.targets = out.surfaces;
    else
      out.targets = {m_surface && std::ranges::contains(out.surfaces, *m_surface) ? *m_surface : out.surfaces.front()};
  }
  return out;
}

bool WardrobePanel::square(const Now& now) const {
  if(!now.prop || now.targets.empty())
    return true;
  const std::string key = std::format("{}|{}", now.prop->id, now.targets.front());
  if(m_square && m_square->first == key)
    return m_square->second;
  const scene::MaterialEdits& edits = doc::editsOf(*now.prop, now.targets.front());
  return std::abs(double(edits.number(edit::kUvScaleU).value_or(kOwnTiles)) - double(edits.number(edit::kUvScaleV).value_or(kOwnTiles)))
         < kSquareNear;
}

std::string WardrobePanel::layoutKey(const Now& now) const {
  if(!now.prop || !now.prop->figure)
    return "none";
  std::string key = std::format("{}|{}|{}|{}|{}|{}|{}|{}|{}|{}", now.prop->id,
                                static_cast<const void*>(now.prop->figure.get()), now.entry ? now.entry->key : std::string(),
                                m_all, square(now), static_cast<const void*>(m_index.get()), m_session.dressing(now.prop->id),
                                m_session.restyling(now.prop->id), m_fabricPictures.size(), m_landing.size());
  for(const WornPiece& piece : now.pieces)
    key += std::format("|{}{}", piece.key, piece.shown);
  if(now.prop->materials)
    for(const auto& [item, color] : now.prop->materials->choices.colors)
      key += std::format("|c{}={}", item, color);
  // what the rows of the surfaces edited show: their maps, which are swapped, and their fabric
  const std::span<const scene::SurfaceFacts> facts = doc::surfacesOf(*now.prop);
  for(const uint32_t m : now.targets) {
    key += std::format("|t{}", m);
    const scene::MaterialEdits& edits = doc::editsOf(*now.prop, m);
    for(const MapSlot& slot : kMapSlots)
      key += std::format("{}{}", edits.has(slot.key) ? "e" : "", m < facts.size() ? facts[m].maps.*slot.path : std::string());
    key += std::format("|f{}", edits.text(edit::kFabric).value_or(""));
    for(const std::string_view tiling : kTilingKeys)
      key += edits.has(tiling) ? "u" : "-";
  }
  return key;
}

void WardrobePanel::refresh() {
  const doc::Scene& scene = *m_session.document().scene;
  // the figure the Morphs and Pose tabs edit, by their rule
  std::vector<FigureCandidate> figures;
  for(const doc::Prop& prop : scene.props)
    if(prop.figure && prop.shaping)
      figures.push_back({.id = prop.id, .character = prop.kindName == kCharacterKind});
  const uint32_t selected = m_session.selected();
  if(std::ranges::contains(figures, selected, &FigureCandidate::id))
    m_lastFigure = selected;
  const uint32_t target = morphTarget(figures, selected, m_lastFigure);
  if(target != m_prop) {
    m_prop = target;
    m_chosen.clear();
    m_surface.reset();
    m_all = false;
  }
  // a click on something it wears picks its row and the surface hit
  if(m_session.pickCount() != m_picksSeen) {
    m_picksSeen           = m_session.pickCount();
    const doc::Prop* prop = scene.find(m_prop);
    if(prop && prop->figure && prop->model && m_session.selected() == m_prop && m_session.selectedPart()) {
      const uint32_t part = *m_session.selectedPart();
      for(const daz::EditableFigure::Item& item : prop->figure->items())
        if(std::ranges::contains(item.parts, part)) {
          m_chosen = item.key;
          m_surface = part < prop->model->parts.size() ? std::optional(prop->model->parts[part].material) : std::nullopt;
          m_all = false;
        }
    }
  }
  // built again once the event that changed what it shows is done: a row's own button or slider may be
  // what changed it, and isn't deleted under itself
  if(std::string key = layoutKey(now()); key != m_layout) {
    m_layout = std::move(key);
    if(!std::exchange(m_rebuildPending, true))
      QMetaObject::invokeMethod(
          this,
          [this] {
            m_rebuildPending = false;
            rebuild(now());
            m_controls.refresh();
          },
          Qt::QueuedConnection);
  }
  m_controls.refresh();
}

void WardrobePanel::rebuild(const Now& now) {
  // the sections of before go, with what shows them again
  while(QLayoutItem* item = m_body->takeAt(0)) {
    delete item->widget();
    delete item;
  }
  m_controls = Controls();
  m_refresh.clear();
  if(!now.prop || !now.prop->figure) {
    m_who->setText(tr("No DAZ figure to dress.\nSelect one in the Scene tab, or click it in the viewport."));
    return;
  }
  QString busy;
  if(m_session.dressing(now.prop->id))
    busy = tr(" · putting on…");
  else if(m_session.restyling(now.prop->id))
    busy = tr(" · colouring…");
  m_who->setText(tr("What %1 wears%2").arg(text(now.prop->name), busy));
  buildList(now);
  if(!now.entry)
    return;
  const WornPiece& first = now.pieces[now.entry->pieces.front()];
  if(shelfOf(first) == Shelf::Body) {
    // part of the body: its surfaces are the Material tab's; brows' and lashes' colour is here too, as
    // the old Material tab had it for them
    const bool hairy = saysBrowOrLash(first.label);
    m_body->addWidget(note(
        hairy ? tr("%1 is part of the face: its colour is below, its surfaces in the Material tab.").arg(text(now.entry->label)) :
                tr("%1 is part of the body: its colour and surfaces are in the Material tab.").arg(text(now.entry->label))));
    auto* open = new QPushButton(tr("Open in Material"));
    if(!now.surfaces.empty())
      connect(open, &QPushButton::clicked, this, [this, prop = now.prop->id, surfaces = now.surfaces, name = now.entry->label] {
        m_showMaterial(prop, surfaces.front(), surfaces, name);
      });
    m_body->addWidget(buttonRow({open}));
    if(hairy)
      buildColour(now);
    return;
  }
  buildColour(now);
  buildFit(now);
  buildParts(now);
  buildSurface(now);
  // a hair has no maps, tiling or weave to change (the old app's)
  if(now.targets.empty() || first.hair)
    return;
  buildMaps(now);
  buildTiling(now);
  buildFabric(now);
}

void WardrobePanel::buildList(const Now& now) {
  auto*        section = new Section(tr("Worn"), QStringLiteral("wardrobe.worn"));
  QFormLayout* form    = section->form();
  m_body->addWidget(section);
  const uint32_t prop = now.prop->id;
  if(wardrobeCount(now.shelves) == 0) {
    auto* empty =
        new QLabel(tr("%1 wears nothing yet: clothing, shoes and hair from the Library go on %1.").arg(text(now.prop->name)));
    empty->setWordWrap(true);
    form->addRow(empty);
  }
  auto* add = new QPushButton(tr("Open the Library"));
  add->setToolTip(tr("Clothing, shoes and hair from it go on %1: Put on figure (a second time takes it off; Shift adds it "
                     "to the scene as a prop of its own)")
                      .arg(text(now.prop->name)));
  connect(add, &QPushButton::clicked, this, [this] { m_openLibrary(); });
  form->addRow(buttonRow({add}));
  for(const WornShelf& shelf : now.shelves) {
    // a heading folds as a section does; Body, rarely wanted, starts shut
    const QString key  = QStringLiteral("%1%2").arg(kShelfKey, text(shelfTitle(shelf.shelf)));
    const bool    open = QSettings().value(key, shelf.shelf != Shelf::Body).toBool();
    auto*         head = new QToolButton;
    head->setText(QStringLiteral("%1  %2").arg(text(shelfTitle(shelf.shelf))).arg(shelf.entries.size()));
    head->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    head->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    head->setAutoRaise(true);
    connect(head, &QToolButton::clicked, this, [this, key, open] {
      QSettings().setValue(key, !open);
      m_layout.clear();  // built again, folded the other way
      refresh();
    });
    form->addRow(head);
    if(!open)
      continue;
    for(const WornEntry& entry : shelf.entries) {
      std::vector<std::string> keys;
      size_t                   shown = 0;
      for(const size_t p : entry.pieces) {
        keys.push_back(now.pieces[p].key);
        shown += now.pieces[p].shown ? 1 : 0;
      }
      auto* row    = new QWidget;
      auto* layout = new QHBoxLayout(row);
      layout->setContentsMargins(0, 0, 0, 0);
      // shown or hidden, each piece of it as one step; some shown, partly
      auto* eye = new QCheckBox;
      eye->setTristate(shown > 0 && shown < keys.size());
      eye->setCheckState(shown == keys.size() ? Qt::Checked : shown == 0 ? Qt::Unchecked : Qt::PartiallyChecked);
      eye->setToolTip(shown == keys.size() ? tr("Shown: untick to hide it, kept on") :
                      shown == 0 ? tr("Hidden: tick to show it") :
                                   tr("%1 of %2 parts shown: untick to hide them all").arg(shown).arg(keys.size()));
      connect(eye, &QCheckBox::clicked, this,
              [this, prop, keys, shown] { m_session.setItemsShown(prop, keys, shown == 0); });
      layout->addWidget(eye);
      // its name: picks it; its parts, and a mark when something of it was changed
      bool edited = false;
      for(const size_t p : entry.pieces) {
        const auto& item = now.prop->figure->items()[p];
        edited           = edited
                           || (now.prop->materials
                               && std::ranges::contains(now.prop->materials->choices.colors, item.key,
                                                        &std::pair<std::string, std::string>::first));
        for(const uint32_t m : item.materials)
          edited = edited || !doc::editsOf(*now.prop, m).empty();
      }
      QString label = text(entry.label);
      if(entry.pieces.size() > 1)
        label += tr(" · %1 parts").arg(entry.pieces.size());
      if(edited)
        label += QStringLiteral(" •");
      auto* name = new QPushButton(label);
      name->setFlat(true);
      name->setCheckable(true);
      name->setChecked(now.entry && now.entry->key == entry.key);
      name->setStyleSheet(QStringLiteral("text-align: left"));
      name->setToolTip(now.pieces[entry.pieces.front()].asset.empty() ? tr("From the figure's own file") :
                                                                        text(now.pieces[entry.pieces.front()].asset));
      if(shown == 0)
        name->setStyleSheet(QStringLiteral("text-align: left; color: palette(mid)"));
      connect(name, &QPushButton::clicked, this, [this, key = entry.key] {
        m_chosen = key;
        m_surface.reset();
        m_all = false;
        refresh();
      });
      layout->addWidget(name, 1);
      auto* off = new QToolButton;
      off->setText(QStringLiteral("×"));
      off->setAutoRaise(true);
      off->setToolTip(tr("Take %1 off (Undo puts it back on)").arg(text(entry.label)));
      connect(off, &QToolButton::clicked, this, [this, prop, keys] { m_session.takeOffItems(prop, keys); });
      layout->addWidget(off);
      form->addRow(row);
    }
  }
}

const WardrobePanel::Landing* WardrobePanel::landing(const std::vector<std::string>& keys, std::vector<ColourFile> files) {
  // asked again for each figure the prop is (a wear makes another), and each row of it
  const doc::Prop* prop = m_session.document().scene->find(m_prop);
  std::string      id   = std::format("{}|{}", m_prop, static_cast<const void*>(prop ? prop->figure.get() : nullptr));
  for(const std::string& key : keys)
    id += "|" + key;
  if(const auto found = m_landing.find(id); found != m_landing.end())
    return found->second.lands.empty() ? nullptr : &found->second;
  auto lands = m_session.presetsOnItems(m_prop, keys);
  if(!lands)
    return nullptr;
  m_landing[id].files = files;
  // read on the worker: the presets are files of the library, their reach on the item's surfaces
  m_worker.post([this, id, lands = std::move(lands), files = std::move(files)] {
    std::vector<std::string> paths;
    for(const ColourFile& file : files)
      paths.push_back(file.path);
    std::vector<uint8_t> told = lands(paths);
    told.resize(files.size(), 0);
    QMetaObject::invokeMethod(
        this,
        [this, id, told = std::move(told)]() mutable {
          if(const auto at = m_landing.find(id); at != m_landing.end())
            at->second.lands = std::move(told);
          m_layout.clear();  // its colours listed
          refresh();
        },
        Qt::QueuedConnection);
  });
  return nullptr;
}

void WardrobePanel::buildColour(const Now& now) {
  const uint32_t           prop  = now.prop->id;
  const WornPiece&         first = now.pieces[now.entry->pieces.front()];
  std::vector<std::string> keys;
  for(const size_t p : now.entry->pieces)
    keys.push_back(now.pieces[p].key);
  auto*        section = new Section(tr("Colour"), QStringLiteral("wardrobe.colour"));
  QFormLayout* form    = section->form();
  m_body->addWidget(section);

  // its colours: its product's material presets that land on it (the old app's colorChoices: its own
  // colours and its product's, not another piece's or a renderer's twin), each with its picture
  const library::File*    worn = fileOf(first.asset);
  std::vector<ColourFile> files;
  if(worn && worn->product != library::kNoProduct)
    for(const uint32_t f : m_index->products[worn->product].files)
      if(const library::File& preset = m_index->files[f]; preset.kind == library::Kind::Material)
        files.push_back({.path = preset.path, .name = preset.name});
  const Landing*                   told    = files.empty() ? nullptr : landing(keys, files);
  const std::vector<size_t>        offered = told ? colourChoices(told->files, told->lands) : std::vector<size_t>{};
  const std::optional<std::string> colour  = [&]() -> std::optional<std::string> {
    if(!now.prop->materials)
      return std::nullopt;
    const auto& colors = now.prop->materials->choices.colors;
    const auto  found  = std::ranges::find(colors, first.key, &std::pair<std::string, std::string>::first);
    return found == colors.end() || found->second.empty() ? std::nullopt : std::optional(found->second);
  }();
  const auto named =
      colour ? std::ranges::find(files, pathKey(*colour), [](const ColourFile& f) { return pathKey(f.path); }) : files.end();
  auto* said = new QLabel(tr("Colour: %1%2")
                              .arg(!colour              ? tr("as worn") :
                                   named != files.end() ? text(named->name) :
                                                          text(fileTitle(*colour)),
                                   colour && m_session.colourPicked(prop, first.key, *colour) ?
                                       tr(" · its installed Iray material, picked as it went on (a 3Delight item)") :
                                       QString()));
  said->setWordWrap(true);
  form->addRow(said);
  const auto pictureOf = [&](const std::string& path) {
    const library::File* file = fileOf(path);
    return file && !file->thumbnail.empty() ? QString::fromStdWString(m_index->onDisk(file->root, file->thumbnail).wstring()) :
                                              QString();
  };
  if(!m_index || files.empty() || offered.empty()) {
    auto* none = new QLabel(
        !m_index ? tr("The Library lists its colours once it is read: open it.") :
        files.empty() ? tr("No colour presets for %1 in the Library: the tint below colours it.").arg(text(now.entry->label)) :
        !told ? tr("Finding its colours in the Library…") :
                tr("None of its product's material presets is for %1: the tint below colours it.").arg(text(now.entry->label)));
    none->setWordWrap(true);
    form->addRow(none);
  } else {
    auto* list = new QListWidget;
    list->setViewMode(QListView::IconMode);
    list->setResizeMode(QListView::Adjust);
    list->setMovement(QListView::Static);
    list->setWrapping(true);
    list->setIconSize(QSize(kColourPicture, kColourPicture));
    list->setGridSize(QSize(kColourPicture + kColourCellPad, kColourPicture + kColourCellPad));
    list->setFixedHeight(kColourRows * (kColourPicture + kColourCellPad) + kColourListFoot);
    list->setWordWrap(true);
    // as worn: the item's own picture (the old app's)
    const auto tile = [&](const QString& name, const QString& tip, const QString& path, const QString& picture) {
      auto* entry = new QListWidgetItem(name, list);
      entry->setToolTip(tip);
      entry->setData(Qt::UserRole, path);
      if(!picture.isEmpty())
        m_refresh.push_back([this, entry, picture] {
          if(const QPixmap found = m_pictures->find(picture, kColourPicture, devicePixelRatioF()); !found.isNull())
            entry->setIcon(QIcon(found));
        });
    };
    tile(tr("As worn"), tr("The colour %1 was worn with").arg(text(now.entry->label)), QString(), pictureOf(first.asset));
    int current = colour ? -1 : 0;
    for(const size_t f : offered) {
      const ColourFile& file = told->files[f];
      if(colour && pathKey(file.path) == pathKey(*colour))
        current = list->count();
      tile(text(file.name), text(file.path), text(file.path), pictureOf(file.path));
    }
    list->setCurrentRow(current);
    for(const auto& show : m_refresh)
      show();
    list->setEnabled(!m_session.restyling(prop));
    connect(list, &QListWidget::itemClicked, this, [this, prop, keys](QListWidgetItem* item) {
      m_session.setItemColor(prop, keys, item->data(Qt::UserRole).toString().toStdString());
    });
    form->addRow(list);
  }

  // a tint over its colour, every hair surface of it at once (a scalp cap's not), else every surface
  std::vector<uint32_t>                      tinted;
  const std::span<const scene::SurfaceFacts> facts = doc::surfacesOf(*now.prop);
  for(const uint32_t m : now.surfaces)
    if(m < facts.size() && facts[m].kind == scene::SurfaceKind::Hair)
      tinted.push_back(m);
  if(tinted.empty())
    tinted = now.surfaces;
  const glm::vec3 start = first.hair ? kHairTint : kGreyTint;
  const QString baked = tr("Moves its colour's mean, its detail kept: baked into its texture as its materials are made again");
  const auto tintedNow = [this, tinted] {
    const doc::Prop* p = m_session.document().scene->find(m_prop);
    return p && !tinted.empty() && doc::editsOf(*p, tinted.front()).has(edit::kRecolor);
  };
  m_controls.color(
      form, tr("Tint"), baked,
      [this, tinted, start] {
        const doc::Prop* p = m_session.document().scene->find(m_prop);
        return p && !tinted.empty() ? doc::editsOf(*p, tinted.front()).color(edit::kRecolor).value_or(start) : start;
      },
      [this, prop, tinted, label = now.entry->label](glm::vec3 color) {
        m_session.setMaterialValues(prop, tinted, {{std::string(edit::kRecolor), scene::EditValue(color)}},
                                    std::format("Tint {}", label));
      });
  // a hair's colours to pick from (the old app's hair swatches)
  if(first.hair && !tinted.empty()) {
    auto* swatches = new QWidget;
    auto* grid     = new QGridLayout(swatches);
    grid->setContentsMargins(0, 0, 0, 0);
    int at = 0;
    for(const Swatch& swatch : kHairSwatches) {
      auto*   button = new QToolButton;
      QPixmap chip(kSwatch, kSwatch);
      chip.fill(QColor::fromRgb(QRgb(swatch.rgb)));
      button->setIcon(QIcon(chip));
      button->setIconSize(QSize(kSwatch, kSwatch));
      button->setAutoRaise(true);
      button->setToolTip(tr("%1: a tint of it").arg(tr(swatch.name)));
      connect(button, &QToolButton::clicked, this, [this, prop, tinted, swatch, label = now.entry->label] {
        m_session.setMaterialValues(prop, tinted,
                                    {{std::string(edit::kRecolor), scene::EditValue(scene::linearFromSrgb(swatch.rgb))}},
                                    std::format("Tint {} {}", label, swatch.name));
      });
      grid->addWidget(button, at / kSwatchColumns, at % kSwatchColumns);
      ++at;
    }
    form->addRow(tr("Hair colours"), swatches);
  }
  m_controls.slider(
      form, tr("Strength"), baked, kStrength,
      [this, tinted] {
        const doc::Prop* p = m_session.document().scene->find(m_prop);
        return p && !tinted.empty() ?
                   double(doc::editsOf(*p, tinted.front()).number(edit::kRecolorStrength).value_or(kOwnStrength)) :
                   double(kOwnStrength);
      },
      [this, prop, tinted, label = now.entry->label](double x) {
        m_session.setMaterialValues(prop, tinted, {{std::string(edit::kRecolorStrength), scene::EditValue(float(x))}},
                                    std::format("Tint strength {}", label));
      },
      tintedNow,
      {.edited =
           [this, tinted] {
             const doc::Prop* p = m_session.document().scene->find(m_prop);
             return p && !tinted.empty() && doc::editsOf(*p, tinted.front()).has(edit::kRecolorStrength);
           },
       .unset =
           [this, prop, tinted, label = now.entry->label] {
             m_session.setMaterialValues(prop, tinted, {{std::string(edit::kRecolorStrength), std::nullopt}},
                                         std::format("Tint strength {}", label));
           }});
  m_controls.action(
      form, {}, tr("Back to the colour of the preset on it"), [this] { return tr("Reset tint"); },
      [this, prop, tinted, label = now.entry->label] {
        m_session.setMaterialValues(prop, tinted,
                                    {{std::string(edit::kRecolor), std::nullopt}, {std::string(edit::kRecolorStrength), std::nullopt}},
                                    std::format("Reset the tint of {}", label));
      },
      tintedNow);
}

void WardrobePanel::buildFit(const Now& now) {
  const daz::EditableFigure& figure = *now.prop->figure;
  std::vector<uint32_t>      dials;
  for(uint32_t d = 0; d < figure.itemDials().size(); ++d)
    if(std::ranges::contains(now.entry->pieces, size_t(figure.itemDials()[d].item)))
      dials.push_back(d);
  if(dials.empty())
    return;
  auto*        section = new Section(tr("Fit"), QStringLiteral("wardrobe.fit"));
  QFormLayout* form    = section->form();
  m_body->addWidget(section);
  const bool     many = now.entry->pieces.size() > 1;
  const uint32_t prop = now.prop->id;
  for(const uint32_t d : dials) {
    const daz::EditableFigure::ItemDial& dial  = figure.itemDials()[d];
    QString                              label = text(dial.label);
    if(many)
      label += QStringLiteral(" · %1").arg(text(figure.items()[dial.item].label));
    const auto set = [this, prop, name = dial.name, label = dial.label](float value) {
      m_session.setDials(prop, {{name, value}}, std::format("Set {}", label), std::format("wardrobe dial {}", name));
    };
    m_controls.slider(
        form, label, tr("%1's own dial: how it fits, or how it is styled").arg(text(figure.items()[dial.item].label)),
        Range{.min = dial.min, .max = dial.max, .step = kDialStep, .decimals = kDialDecimals},
        [this, name = dial.name, loaded = dial.loaded] {
          const doc::Prop* p = m_session.document().scene->find(m_prop);
          if(!p || !p->shaping)
            return double(loaded);
          const auto at = p->shaping->dials.find(name);
          return double(at == p->shaping->dials.end() ? loaded : at->second);
        },
        [set](double value) { set(float(value)); }, {},
        // set back where its file stands it, it is no longer the user's (Session::setDials)
        {.edited =
             [this, name = dial.name] {
               const doc::Prop* p = m_session.document().scene->find(m_prop);
               return p && p->shaping && p->shaping->dials.contains(name);
             },
         .unset = [set, loaded = dial.loaded] { set(loaded); }});
  }
}

void WardrobePanel::buildParts(const Now& now) {
  if(now.entry->pieces.size() < 2)
    return;
  auto*        section = new Section(tr("Parts"), QStringLiteral("wardrobe.parts"));
  QFormLayout* form    = section->form();
  m_body->addWidget(section);
  const uint32_t prop = now.prop->id;
  for(const size_t p : now.entry->pieces) {
    const WornPiece& piece = now.pieces[p];
    auto*            eye   = new QCheckBox(text(piece.label));
    eye->setChecked(piece.shown);
    eye->setToolTip(piece.shown ? tr("Shown: untick to hide it") : tr("Hidden: tick to show it"));
    connect(eye, &QCheckBox::clicked, this,
            [this, prop, key = piece.key, shown = piece.shown] { m_session.setItemsShown(prop, {key}, !shown); });
    auto* off = new QToolButton;
    off->setText(QStringLiteral("×"));
    off->setAutoRaise(true);
    off->setToolTip(tr("Take %1 off").arg(text(piece.label)));
    connect(off, &QToolButton::clicked, this, [this, prop, key = piece.key] { m_session.takeOffItems(prop, {key}); });
    auto* row = buttonRow({eye});
    static_cast<QHBoxLayout*>(row->layout())->addWidget(off);
    form->addRow(row);
  }
}

void WardrobePanel::buildSurface(const Now& now) {
  if(now.surfaces.empty())
    return;
  auto*        section = new Section(tr("Surface"), QStringLiteral("wardrobe.surface"));
  QFormLayout* form    = section->form();
  m_body->addWidget(section);
  const std::span<const scene::Material> materials = doc::materialsOf(*now.prop);
  auto*                                  surfaces  = new QComboBox;
  surfaces->setToolTip(tr("The surface its maps, tiling and fabric below are of; or click one in the viewport"));
  for(const uint32_t m : now.surfaces) {
    const bool edited = !doc::editsOf(*now.prop, m).empty();
    surfaces->addItem(
        QStringLiteral("%1%2").arg(m < materials.size() ? text(materials[m].name) : tr("(unnamed)"), edited ? " •" : ""), m);
  }
  surfaces->setCurrentIndex(int(std::ranges::find(now.surfaces, now.targets.front()) - now.surfaces.begin()));
  connect(surfaces, &QComboBox::activated, this, [this, surfaces](int row) {
    m_surface = uint32_t(surfaces->itemData(row).toInt());
    refresh();
  });
  form->addRow(surfaces);
  if(now.surfaces.size() > 1) {
    auto* all = new QCheckBox(tr("Every surface of %1 (%2)").arg(text(now.entry->label)).arg(now.surfaces.size()));
    all->setChecked(m_all);
    all->setToolTip(tr("An edit below goes to all of its surfaces, or the one picked"));
    connect(all, &QCheckBox::clicked, this, [this](bool on) {
      m_all = on;
      refresh();
    });
    form->addRow(all);
  }
  // its values in the Material tab, to the surfaces an edit here goes to: all of the row's, or the one
  auto* values = new QPushButton(tr("Its values in Material"));
  values->setToolTip(m_all ? tr("Its colour, gloss, opacity and the rest, in the Material tab: an edit there goes to all of them") :
                             tr("Its colour, gloss, opacity and the rest, in the Material tab"));
  connect(values, &QPushButton::clicked, this,
          [this, prop = now.prop->id, targets = now.targets, all = m_all, name = now.entry->label] {
            m_showMaterial(prop, targets.front(), all ? targets : std::vector<uint32_t>{}, name);
          });
  auto* reset = new QPushButton(tr("Reset"));
  reset->setToolTip(tr("Every surface of %1 as it was worn: values, maps, tiling and fabric (Undo brings the edits back)")
                        .arg(text(now.entry->label)));
  connect(reset, &QPushButton::clicked, this,
          [this, prop = now.prop->id, all = now.surfaces] { m_session.resetMaterials(prop, all); });
  form->addRow(buttonRow({values, reset}));
}

void WardrobePanel::set(std::vector<session::Session::MaterialValue> values, const QString& what) {
  const Now shown = now();
  if(!shown.prop || shown.targets.empty())
    return;
  const std::span<const scene::Material> materials = doc::materialsOf(*shown.prop);
  const QString     of    = shown.targets.size() > 1                 ? tr("%1 surfaces").arg(shown.targets.size()) :
                            shown.targets.front() < materials.size() ? text(materials[shown.targets.front()].name) :
                                                                       QString();
  const std::string error = m_session.setMaterialValues(shown.prop->id, shown.targets, std::move(values),
                                                        tr("%1 of %2").arg(what, of).toStdString());
  m_message->setText(QString::fromStdString(error));
  m_message->setVisible(!error.empty());
}

void WardrobePanel::setLibraries(std::vector<std::filesystem::path> libraries) {
  if(libraries == m_libraries)
    return;
  m_libraries = std::move(libraries);
  ++m_librariesSet;
  m_mapFiles.clear();  // each found again in these, as its row shows it
  m_layout.clear();
  refresh();
}

const WardrobePanel::MapFile* WardrobePanel::mapFile(const std::string& path) {
  if(const auto found = m_mapFiles.find(path); found != m_mapFiles.end())
    return &found->second;
  // a file of the library (a layered image is composited, not a file), found off the UI thread
  const std::string_view rel = std::string_view(path).substr(std::min(path.find_first_not_of("/\\"), path.size()));
  if(rel.empty() || rel.find(':') != std::string_view::npos || !m_mapsAsked.insert(path).second)
    return nullptr;
  m_worker.post([this, path, rel = std::string(rel), roots = m_libraries, set = m_librariesSet] {
    MapFile found;
    for(const std::filesystem::path& root : roots) {
      const std::filesystem::path file = root / std::u8string(rel.begin(), rel.end());
      std::error_code             none;
      if(!std::filesystem::is_regular_file(file, none))
        continue;
      found.file  = file;
      found.bytes = std::filesystem::file_size(file, none);
      found.size  = QImageReader(QString::fromStdWString(file.wstring())).size();  // its header alone
      break;
    }
    QMetaObject::invokeMethod(
        this,
        [this, path, found = std::move(found), set]() mutable {
          m_mapsAsked.erase(path);
          // found in the folders before Preferences changed them: looked for again as the rows show it
          if(set == m_librariesSet)
            m_mapFiles.insert_or_assign(path, std::move(found));
          for(const auto& show : m_refresh)
            show();
        },
        Qt::QueuedConnection);
  });
  return nullptr;
}

void WardrobePanel::buildMaps(const Now& now) {
  auto*        section = new Section(tr("Maps"), QStringLiteral("wardrobe.maps"));
  QFormLayout* form    = section->form();
  m_body->addWidget(section);
  const std::span<const scene::SurfaceFacts> facts = doc::surfacesOf(*now.prop);
  const uint32_t                             first = now.targets.front();
  if(first >= facts.size())
    return;
  const scene::MaterialEdits& edits = doc::editsOf(*now.prop, first);
  for(const MapSlot& slot : kMapSlots) {
    const std::string& path   = facts[first].maps.*slot.path;
    const bool         edited = edits.has(slot.key);
    auto*              row    = new QWidget;
    auto*              layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* picture = new QLabel(QStringLiteral("—"));
    picture->setFixedSize(kMapPicture, kMapPicture);
    picture->setAlignment(Qt::AlignCenter);
    // its name, its extension kept, and its size in pixels and on disk once they are read
    auto* name = new QLabel(path.empty() ? (edited ? tr("Removed") : tr("No map")) : text(fileNameOf(path)));
    name->setToolTip(text(path));
    name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    name->setWordWrap(true);
    if(!path.empty()) {
      const auto show = [this, picture, name, path, title = text(fileNameOf(path))] {
        const MapFile* found = mapFile(path);
        if(!found)
          return;
        if(found->file.empty()) {
          name->setText(tr("%1\nnot in the content folders").arg(title));
          return;
        }
        QString about = bytesText(found->bytes);
        if(found->size.isValid())
          about = tr("%1 × %2 · %3").arg(found->size.width()).arg(found->size.height()).arg(about);
        name->setText(QStringLiteral("%1\n%2").arg(title, about));
        if(const QPixmap made = m_pictures->find(QString::fromStdWString(found->file.wstring()), kMapPicture, devicePixelRatioF());
           !made.isNull())
          picture->setPixmap(made);
      };
      m_refresh.push_back(show);
      show();
    }
    layout->addWidget(picture);
    layout->addWidget(name, 1);
    const std::string key(slot.key);
    auto*             replace = new QToolButton;
    replace->setText(path.empty() ? tr("Add…") : tr("Replace…"));
    replace->setToolTip(
        tr("Another image for its %1 map: one in the content library, or one copied into it").arg(tr(slot.label).toLower()));
    replace->setEnabled(m_copying == 0);
    connect(replace, &QToolButton::clicked, this, [this, key] { swapMap(key); });
    layout->addWidget(replace);
    if(!path.empty()) {
      auto* remove = new QToolButton;
      remove->setText(tr("Remove"));
      remove->setToolTip(tr("Go without a %1 map").arg(tr(slot.label).toLower()));
      connect(remove, &QToolButton::clicked, this, [this, key, label = QString(tr(slot.label))] {
        set({{key, scene::EditValue(std::string())}}, tr("Remove the %1 map").arg(label.toLower()));
      });
      layout->addWidget(remove);
    }
    if(edited) {
      auto* restore = new QToolButton;
      restore->setText(tr("Restore"));
      restore->setToolTip(tr("Back to the surface's own %1 map").arg(tr(slot.label).toLower()));
      connect(restore, &QToolButton::clicked, this, [this, key, label = QString(tr(slot.label))] {
        set({{key, std::nullopt}}, tr("Restore the %1 map").arg(label.toLower()));
      });
      layout->addWidget(restore);
    }
    auto* title = new QLabel(tr(slot.label) + (edited ? QStringLiteral(" •") : QString()));
    title->setToolTip(tr(slot.tip));
    form->addRow(title, row);
  }
  // the surface's other maps (its translucency, a detail map), to be seen, not swapped here
  for(const scene::SurfaceTexture& other : facts[first].textures) {
    if(std::ranges::any_of(kMapSlots, [&](const MapSlot& slot) { return facts[first].maps.*slot.path == other.path; }))
      continue;
    auto* shown = new QLabel(text(fileNameOf(other.path)));
    shown->setToolTip(text(other.path));
    shown->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto* title = new QLabel(text(other.channel));
    title->setToolTip(tr("A map of the surface's %1, as it came (the Material tab's)").arg(text(other.channel)));
    form->addRow(title, shown);
  }
}

void WardrobePanel::swapMap(std::string key) {
  const QString start =
      m_libraries.empty() ? QString() : QString::fromStdWString((m_libraries.front() / "Runtime" / "Textures").wstring());
  QStringList patterns;
  for(const char* extension : kImageExtensions)
    patterns << QStringLiteral("*.%1").arg(QLatin1String(extension));
  const QString path = QFileDialog::getOpenFileName(this, tr("Choose a map"), start, tr("Images (%1)").arg(patterns.join(' ')));
  if(path.isEmpty())
    return;
  // the surfaces it goes on are those of now; read, checked and copied into the library off the UI thread
  ++m_copying;
  m_layout.clear();
  refresh();
  m_worker.post([this, file = std::filesystem::path(path.toStdWString()), roots = m_libraries, key] {
    auto rel = libraryImage(file, roots);
    QMetaObject::invokeMethod(
        this,
        [this, rel = std::move(rel), key]() mutable {
          --m_copying;
          m_layout.clear();
          if(rel)
            set({{key, scene::EditValue(*rel)}}, tr("Swap the map"));
          else {
            m_message->setText(QString::fromStdString(rel.error()));
            m_message->setVisible(true);
          }
          refresh();
        },
        Qt::QueuedConnection);
  });
}

void WardrobePanel::buildTiling(const Now& now) {
  auto*        section = new Section(tr("Tiling"), QStringLiteral("wardrobe.tiling"));
  QFormLayout* form    = section->form();
  m_body->addWidget(section);
  const uint32_t first = now.targets.front();
  const auto     value = [this, first](std::string_view key, float own) {
    const doc::Prop* p = m_session.document().scene->find(m_prop);
    return p ? double(doc::editsOf(*p, first).number(key).value_or(own)) : double(own);
  };
  // a slider's edit: marked, and taken off by its button
  const auto unsetOf = [this, first](std::vector<std::string_view> keys, QString what) -> Unset {
    return {.edited =
                [this, first, keys] {
                  const doc::Prop* p = m_session.document().scene->find(m_prop);
                  return p && std::ranges::any_of(keys, [&](std::string_view key) {
                           return doc::editsOf(*p, first).has(key);
                         });
                },
            .unset =
                [this, keys, what] {
                  std::vector<session::Session::MaterialValue> values;
                  for(const std::string_view key : keys)
                    values.emplace_back(std::string(key), std::nullopt);
                  set(std::move(values), what);
                }};
  };
  const QString tiles = tr("How many times the maps repeat, times the surface's own tiling (a fabric's weave keeps its own size)");
  const bool keepSquare = square(now);
  if(keepSquare)
    m_controls.slider(
        form, tr("Tiles"), tiles, kTiles, [value] { return value(edit::kUvScaleU, kOwnTiles); },
        [this](double x) {
          set({{std::string(edit::kUvScaleU), scene::EditValue(float(x))},
               {std::string(edit::kUvScaleV), scene::EditValue(float(x))}},
              tr("Tiles"));
        },
        {}, unsetOf({edit::kUvScaleU, edit::kUvScaleV}, tr("Tiles as they came")));
  else {
    m_controls.slider(
        form, tr("Tiles across"), tiles, kTiles, [value] { return value(edit::kUvScaleU, kOwnTiles); },
        [this](double x) { set({{std::string(edit::kUvScaleU), scene::EditValue(float(x))}}, tr("Tiles across")); }, {},
        unsetOf({edit::kUvScaleU}, tr("Tiles across as they came")));
    m_controls.slider(
        form, tr("Tiles down"), tiles, kTiles, [value] { return value(edit::kUvScaleV, kOwnTiles); },
        [this](double x) { set({{std::string(edit::kUvScaleV), scene::EditValue(float(x))}}, tr("Tiles down")); }, {},
        unsetOf({edit::kUvScaleV}, tr("Tiles down as they came")));
  }
  auto* square = new QCheckBox(tr("Keep square"));
  square->setChecked(keepSquare);
  square->setToolTip(
      tr("Across and down repeat the same number of times, so the tiles keep the shape the surface gave them. "
         "Ticking it gives both the tiling across"));
  connect(square, &QCheckBox::clicked, this, [this, value, key = std::format("{}|{}", now.prop->id, first)](bool on) {
    m_square = std::pair(key, on);
    if(on && value(edit::kUvScaleU, kOwnTiles) != value(edit::kUvScaleV, kOwnTiles))
      set({{std::string(edit::kUvScaleV), scene::EditValue(float(value(edit::kUvScaleU, kOwnTiles)))}}, tr("Tiles"));
    refresh();
  });
  form->addRow(square);
  m_controls.slider(
      form, tr("Offset across"), tr("Slides the maps across, in tiles"), kOffset,
      [value] { return value(edit::kUvOffsetU, 0.0f); },
      [this](double x) { set({{std::string(edit::kUvOffsetU), scene::EditValue(float(x))}}, tr("Offset across")); }, {},
      unsetOf({edit::kUvOffsetU}, tr("No offset across")));
  m_controls.slider(
      form, tr("Offset down"), tr("Slides the maps down, in tiles"), kOffset,
      [value] { return value(edit::kUvOffsetV, 0.0f); },
      [this](double x) { set({{std::string(edit::kUvOffsetV), scene::EditValue(float(x))}}, tr("Offset down")); }, {},
      unsetOf({edit::kUvOffsetV}, tr("No offset down")));
  m_controls.slider(
      form, tr("Rotation"), tr("Turns the maps counter-clockwise"), kTurn,
      [value] { return value(edit::kUvRotation, 0.0f); },
      [this](double x) { set({{std::string(edit::kUvRotation), scene::EditValue(float(x))}}, tr("Rotation")); }, {},
      unsetOf({edit::kUvRotation}, tr("No rotation")));
  m_controls.action(
      form, {}, tr("The maps as the surface came: its own tiling, no offset, no turn"),
      [this] { return tr("Reset tiling"); },
      [this] {
        std::vector<session::Session::MaterialValue> values;
        for(const std::string_view key : kTilingKeys)
          values.emplace_back(std::string(key), std::nullopt);
        set(std::move(values), tr("Reset the tiling"));
      });
}

void WardrobePanel::makeFabricPictures() {
  if(std::exchange(m_fabricsAsked, true))
    return;
  m_worker.post([this] {
    std::map<std::string, QImage> made;
    for(const scene::FabricInfo& fabric : scene::fabricInfos())
      if(const auto tile = scene::makeFabric(fabric.key)) {
        QImage image(int(scene::kFabricPreviewSize), int(scene::kFabricPreviewSize), QImage::Format_Grayscale8);
        for(int y = 0; y < image.height(); ++y)
          std::copy_n(tile->preview.data() + size_t(y) * scene::kFabricPreviewSize, scene::kFabricPreviewSize, image.scanLine(y));
        made.emplace(std::string(fabric.key), std::move(image));
      }
    QMetaObject::invokeMethod(
        this,
        [this, made = std::move(made)]() mutable {
          m_fabricPictures = std::move(made);
          refresh();
        },
        Qt::QueuedConnection);
  });
}

void WardrobePanel::buildFabric(const Now& now) {
  makeFabricPictures();
  auto*        section = new Section(tr("Fabric"), QStringLiteral("wardrobe.fabric"));
  QFormLayout* form    = section->form();
  m_body->addWidget(section);
  const uint32_t                   first   = now.targets.front();
  const std::optional<std::string> current = doc::editsOf(*now.prop, first).text(edit::kFabric);
  auto*                            grid    = new QWidget;
  auto*                            tiles   = new QGridLayout(grid);
  tiles->setContentsMargins(0, 0, 0, 0);
  const auto add = [&](int at, const QString& label, const QString& tip, const std::string& key) {
    auto* tile = new QToolButton;
    tile->setText(label);
    tile->setToolTip(tip);
    tile->setCheckable(true);
    tile->setChecked(current.value_or(std::string()) == key);
    tile->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    tile->setIconSize(QSize(kFabricPicture, kFabricPicture));
    if(const auto picture = m_fabricPictures.find(key); picture != m_fabricPictures.end())
      tile->setIcon(QIcon(QPixmap::fromImage(picture->second)));
    connect(tile, &QToolButton::clicked, this, [this, key, label] {
      if(key.empty())
        set({{std::string(edit::kFabric), std::nullopt},
             {std::string(edit::kFabricScale), std::nullopt},
             {std::string(edit::kFabricStrength), std::nullopt}},
            tr("No fabric"));
      else
        set({{std::string(edit::kFabric), scene::EditValue(key)}}, tr("Fabric %1").arg(label));
    });
    tiles->addWidget(tile, at / kFabricColumns, at % kFabricColumns);
  };
  add(0, tr("None"), tr("No fabric weave: the surface's own maps alone"), std::string());
  int at = 1;
  for(const scene::FabricInfo& fabric : scene::fabricInfos())
    add(at++, text(fabric.label), text(fabric.title), std::string(fabric.key));
  form->addRow(grid);
  if(!current || current->empty()) {
    auto* weave = new QLabel(
        tr("A weave laid over the surface as fine relief and roughness, at its real size (not drawn yet: kept and saved)."));
    weave->setWordWrap(true);
    form->addRow(weave);
    return;
  }
  const auto value = [this, first](std::string_view key) {
    const doc::Prop* p = m_session.document().scene->find(m_prop);
    return p ? double(doc::editsOf(*p, first).number(key).value_or(kOwnFabric)) : double(kOwnFabric);
  };
  // each slider's edit taken off by its button, so the file leaves the key out (not 1 typed back)
  const auto unsetOf = [this, first](std::string_view key, QString what) -> Unset {
    return {.edited =
                [this, first, key] {
                  const doc::Prop* p = m_session.document().scene->find(m_prop);
                  return p && doc::editsOf(*p, first).has(key);
                },
            .unset = [this, key, what] { set({{std::string(key), std::nullopt}}, what); }};
  };
  m_controls.slider(
      form, tr("Scale"), tr("The weave's size, times its natural size: 2 is twice as coarse"), kFabricScale,
      [value] { return value(edit::kFabricScale); },
      [this](double x) { set({{std::string(edit::kFabricScale), scene::EditValue(float(x))}}, tr("Fabric scale")); },
      {}, unsetOf(edit::kFabricScale, tr("Fabric scale as it comes")));
  m_controls.slider(
      form, tr("Strength"), tr("How deep the weave's relief looks"), kFabricStrength,
      [value] { return value(edit::kFabricStrength); },
      [this](double x) {
        set({{std::string(edit::kFabricStrength), scene::EditValue(float(x))}}, tr("Fabric strength"));
      },
      {}, unsetOf(edit::kFabricStrength, tr("Fabric strength as it comes")));
}

std::vector<std::string> WardrobePanel::irayCandidates(const std::string& file) const {
  std::vector<std::string> out;
  const library::File*     worn = fileOf(file);
  if(worn && worn->product != library::kNoProduct)
    for(const uint32_t f : m_index->products[worn->product].files)
      if(const library::File& preset = m_index->files[f]; preset.kind == library::Kind::Material && out.size() < kIrayCandidates)
        out.push_back(preset.path);
  return out;
}

QString WardrobePanel::putOnAsColour(const library::File& file, uint32_t figure, std::function<void()> otherwise) {
  const doc::Prop* prop = m_session.document().scene->find(figure);
  if(!m_index || file.kind != library::Kind::Material || file.product == library::kNoProduct || !prop || !prop->figure)
    return {};
  // the pieces of its product the figure wears, each file's keys; and those it doesn't
  const library::Product&               product = m_index->products[file.product];
  std::vector<std::vector<std::string>> worn;
  std::vector<std::string>              unworn;
  for(const uint32_t f : product.files)
    if(const library::File& piece = m_index->files[f]; piece.kind == library::Kind::Wardrobe || piece.kind == library::Kind::Hair) {
      if(std::vector<std::string> keys = m_session.itemsFrom(figure, piece.path); !keys.empty())
        worn.push_back(std::move(keys));
      else
        unworn.push_back(piece.path);
    }
  const QString name = text(file.name);
  if(!worn.empty()) {
    // on the pieces it lands on, as their colour; else as any preset goes on
    std::vector<std::function<std::vector<uint8_t>(std::span<const std::string>)>> lands;
    for(const std::vector<std::string>& keys : worn)
      lands.push_back(m_session.presetsOnItems(figure, keys));
    if(std::ranges::any_of(lands, [](const auto& tell) { return !tell; }))
      return {};
    m_worker.post([this, figure, path = file.path, worn = std::move(worn), lands = std::move(lands), otherwise] {
      std::vector<std::string> keys;
      for(size_t i = 0; i < worn.size(); ++i)
        if(lands[i](std::span<const std::string>(&path, 1)).front())
          keys.insert(keys.end(), worn[i].begin(), worn[i].end());
      QMetaObject::invokeMethod(
          this,
          [this, figure, path, keys = std::move(keys), otherwise] {
            if(keys.empty())
              otherwise();
            else
              m_session.setItemColor(figure, keys, path);
          },
          Qt::QueuedConnection);
    });
    return tr("Colouring with %1…").arg(name);
  }
  // wearing none of it: a product of one piece (not a character's, whose presets are her skin's) puts
  // it on in this colour, as the old Library wore a swatch's item first
  if(unworn.size() != 1 || (product.kinds & library::kindBit(library::Kind::Figure)))
    return {};
  m_session.putOn(figure, unworn.front(), file.path);
  return tr("Putting %1 on in %2…").arg(text(fileTitle(unworn.front())), name);
}

}  // namespace fv::app
