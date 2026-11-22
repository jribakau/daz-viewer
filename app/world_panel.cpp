#include "app/world_panel.hpp"

#include "app/folders.hpp"
#include "app/planet_map.hpp"
#include "app/section.hpp"
#include "engine/scene/color.hpp"
#include "engine/session/session.hpp"

#include <nvutils/logger.hpp>

#include <QComboBox>
#include <QMetaObject>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>

#include <algorithm>
#include <format>
#include <cmath>
#include <memory>

namespace fv::app {

namespace {

using scene::Backdrop;
using scene::BackdropBody;
using Kind = Backdrop::Kind;

/// The planet files an author made, where the old app kept them: the repository's resources/planets
constexpr char kPlanetsFolder[] = "resources/planets";
/// A slider that makes the planet again sends its value once it has rested this long, ms
constexpr int kLandSettleMs = 300;
/// A log slider's track, steps
constexpr int kLogSteps = 1000;
/// --world's run: how often it looks whether its step is done, ms
constexpr int kExercisePollMs = 100;
/// --world's map: a whole planet this many pixels across, and half as tall
constexpr int kExerciseMapWidth = 512;
/// --world's calmer sea
constexpr double kExerciseWaves = 0.2;

// the sliders' ranges, the old app's (BACKDROP_RANGES, the World tab's steps)
const Range kRadius{.min = Backdrop::kRadiusKm.from, .max = Backdrop::kRadiusKm.to, .step = 1.0, .decimals = 0, .unit = " km"};
const Range kSea{.min = Backdrop::kSea.from, .max = Backdrop::kSea.to, .step = 0.05, .decimals = 2};
const Range kWaves{.min = Backdrop::kWaves.from, .max = Backdrop::kWaves.to, .step = 0.05, .decimals = 2};
const Range kHills{.min = Backdrop::kRelief.from, .max = Backdrop::kRelief.to, .step = 0.05, .decimals = 2};
const Range kAir{.min = Backdrop::kAir.from, .max = Backdrop::kAir.to, .step = 0.5, .decimals = 1, .unit = QString::fromUtf8("×")};
const Range kWind{.min = Backdrop::kWind.from, .max = Backdrop::kWind.to, .step = 1.0, .decimals = 0, .unit = " km/h"};
const Range kAround{.min = -180.0, .max = 180.0, .step = 1.0, .decimals = 0, .unit = QString::fromUtf8("°")};
const Range kUp{.min      = BackdropBody::kElevationDeg.from,
                .max      = BackdropBody::kElevationDeg.to,
                .step     = 1.0,
                .decimals = 0,
                .unit     = QString::fromUtf8("°")};
// a body's radius and distance run over decades (a rock to a giant, next door to far off): their sliders
// are over the exponent, as the old app's (10^-1 to 10^3.3 km, 10^1 to 10^6 km)
constexpr double kBodyRadiusLog[2]   = {-1.0, 3.3};
constexpr double kBodyDistanceLog[2] = {1.0, 6.0};

QLabel* hintLabel() {
  auto* label = new QLabel;
  label->setWordWrap(true);
  label->setForegroundRole(QPalette::PlaceholderText);
  return label;
}

/// A slider over a value's exponent beside a box of the value: `lo` to `hi` decades
void logSlider(Controls&                   controls,
               QFormLayout*                form,
               const QString&              label,
               const QString&              tip,
               const double                range[2],
               std::function<double()>     get,
               std::function<void(double)> set) {
  auto* track = new QSlider(Qt::Horizontal);
  track->setRange(0, kLogSteps);
  auto* number = new QDoubleSpinBox;
  number->setRange(std::pow(10.0, range[0]), std::pow(10.0, range[1]));
  number->setDecimals(2);
  number->setSuffix(" km");
  number->setKeyboardTracking(false);
  auto* row = new QWidget;
  auto* box = new QHBoxLayout(row);
  box->setContentsMargins(0, 0, 0, 0);
  box->addWidget(track, 1);
  box->addWidget(number);
  row->setToolTip(tip);
  form->addRow(label, row);
  const double lo = range[0], hi = range[1];
  QObject::connect(track, &QSlider::valueChanged, track,
                   [set, lo, hi](int at) { set(std::pow(10.0, lo + (hi - lo) * at / kLogSteps)); });
  QObject::connect(number, &QDoubleSpinBox::valueChanged, number, [set](double value) { set(value); });
  controls.onRefresh([track, number, get, lo, hi] {
    const QSignalBlocker quietTrack(track), quietNumber(number);
    const double         value = get();
    track->setValue(int(std::lround((std::log10(std::max(value, 1e-9)) - lo) / (hi - lo) * kLogSteps)));
    number->setValue(value);
  });
}

}  // namespace

WorldPanel::WorldPanel(session::Session& session, std::function<void(const QString&)> tell, QWidget* parent)
    : QWidget(parent)
    , m_session(session)
    , m_tell(std::move(tell))
    , m_download(
          [this](std::function<void()> job) { QMetaObject::invokeMethod(this, std::move(job), Qt::QueuedConnection); },
          [this] { plantsChanged(); }) {
  // the planet files there are: a few small files, read once
  const std::filesystem::path planets = findFolderAbove(QCoreApplication::applicationDirPath().toStdWString(), kPlanetsFolder);
  m_planets = world::planetNames(planets);
  m_session.setPlanetsFolder(planets);
  m_settle.setSingleShot(true);
  m_settle.setInterval(kLandSettleMs);
  connect(&m_settle, &QTimer::timeout, this, [this] {
    if(m_pending)
      m_session.setBackdrop(*std::exchange(m_pending, std::nullopt), gestureKind(), gestureMerge());
    refresh();
  });

  auto*      column  = new QVBoxLayout(this);
  const auto section = [column](const QString& title, const QString& id) {
    auto* s = new Section(title, id);
    column->addWidget(s);
    return s;
  };
  const auto planetKind = [this] { return shown().isPlanet(); };
  const auto ownLand    = [this] { return shown().planet.empty(); };

  // ---- what stands round the scene
  Section*     backdrop = section(tr("Backdrop"), QStringLiteral("world.backdrop"));
  QFormLayout* form     = backdrop->form();
  m_controls.buttons(
      form, {tr("None"), tr("Meadow"), tr("Forest"), tr("Planet")},
      {tr("Nothing beyond the scene but the environment"),
       tr("Grass and flowers round the scene, bushes and firs beyond, and rolling ground out to wooded hills at the horizon. "
          "Its own ground takes the floor's place"),
       tr("A glade in a fir wood that runs to the horizon: ferns, bushes, mossy rocks, stumps and dead wood on a floor of "
          "needles. Its own ground takes the floor's place"),
       tr("A small world under the scene, with land, sea, rivers, lakes and climate, planted by that climate once the plants "
          "are downloaded: stand on it, or fly up until it is seen whole. Its own ground takes the floor's place")},
      4, [this] { return int(shown().kind); }, [this](int kind) { change([kind](Backdrop& b) { b.kind = Kind(kind); }); });
  m_hint = hintLabel();
  form->addRow(m_hint);
  m_controls.onRefresh([this] {
    switch(shown().kind) {
      case Kind::None:
        m_hint->setText(
            tr("Land round the scene, out to the horizon: a meadow among wooded hills, or a glade in a fir "
               "forest. Or a small planet to stand on and fly round."));
        break;
      case Kind::Meadow:
      case Kind::Forest:
        m_hint->clear();  // (the Plants section says how it stands)
        break;
      case Kind::Planet:
        m_hint->clear();
        break;
    }
    m_hint->setVisible(!m_hint->text().isEmpty());
  });

  // ---- the planet
  m_planet = section(tr("Planet"), QStringLiteral("world.planet"));
  form     = m_planet->form();
  m_state  = hintLabel();
  form->addRow(m_state);
  if(!m_planets.empty()) {
    QStringList names{tr("From a seed")};
    for(const world::PlanetName& p : m_planets)
      names << QString::fromStdString(p.name);
    m_controls.choice(
        form, tr("Planet"),
        tr("A planet grown from a seed, or one that was made by hand: its continents, mountain ranges, lakes and plains put "
           "where its author wanted them, with the rain, the rivers and everything that grows worked out over that as on any "
           "other"),
        names,
        [this] {
          const auto found =
              std::ranges::find_if(m_planets, [&](const world::PlanetName& p) { return p.id == shown().planet; });
          return found == m_planets.end() ? 0 : int(found - m_planets.begin()) + 1;
        },
        [this](int i) { change([&](Backdrop& b) { b.planet = i == 0 ? std::string() : m_planets[size_t(i - 1)].id; }); }, planetKind);
  }
  m_controls.slider(
      form, tr("Radius"),
      tr("From the planet's centre to its sea. The smaller it is, the nearer the horizon and the more it curves away "
         "underfoot: a few hundred metres off at 20 km, half a kilometre at 100"),
      kRadius, [this] { return shown().radiusKm; },
      [this](double v) { changeLand([v](Backdrop& b) { b.radiusKm = v; }); }, ownLand);
  m_controls.slider(
      form, tr("Sea"),
      tr("The share of the planet under water: 0 is dry land all over. Wherever the sea reaches, the figures stand on land"),
      kSea, [this] { return shown().sea; }, [this](double v) { changeLand([v](Backdrop& b) { b.sea = v; }); }, ownLand);
  m_controls.slider(
      form, tr("Waves"),
      tr("How the sea runs: its swell and the ripples on it, 0 a still sea. They shape the sun's glitter on it from above, and "
         "under it the bands of light on the sea floor"),
      kWaves, [this] { return shown().waves; }, [this](double v) { change([v](Backdrop& b) { b.waves = v; }); });
  m_controls.slider(
      form, tr("Hills"),
      tr("How high the land stands: hills, and mountains in ranges inland. 0 is flat, with no rivers or lakes. Where the "
         "figures stand it is always level"),
      kHills, [this] { return shown().relief; }, [this](double v) { changeLand([v](Backdrop& b) { b.relief = v; }); }, ownLand);
  m_controls.action(
      form, tr("Arrangement"), tr("Another planet: other continents, and another place to stand"),
      [] { return tr("Shuffle"); }, [this] { change([](Backdrop& b) { b.seed = scene::nextBackdropSeed(b.seed); }); }, ownLand);
  m_fileHint = hintLabel();
  form->addRow(m_fileHint);
  // Go to: where the figures stand, what the planet file names, the nearest of each biome
  auto* goRow = new QWidget;
  auto* goBox = new QHBoxLayout(goRow);
  goBox->setContentsMargins(0, 0, 0, 0);
  m_spots = new QComboBox;
  m_spots->setToolTip(
      tr("Places on the planet: where the figures stand, what its file names (towns, regions, peaks, seas), "
         "and the nearest wood, grassland, steppe, desert, tundra, snowfield and beach that it has, with how "
         "far each is from the figures"));
  m_go = new QPushButton(tr("Go"));
  m_go->setToolTip(tr("Moves the view there: over it a little and looking north, or to the figures"));
  connect(m_go, &QPushButton::clicked, this, [this] {
    const int i = m_spots->currentIndex();
    if(i >= 0 && size_t(i) < m_spotList.size())
      m_session.goToSpot(m_spotList[size_t(i)]);
  });
  goBox->addWidget(m_spots, 1);
  goBox->addWidget(m_go);
  form->addRow(tr("Go to"), goRow);
  m_map = new QPushButton(tr("Map"));
  m_map->setToolTip(
      tr("The planet from above, north up: its land, seas and rivers, and what its planet file puts on it. A "
         "click there copies a latitude and longitude, as a planet file writes them"));
  connect(m_map, &QPushButton::clicked, this, [this] { openMap(); });
  form->addRow(m_map);
  m_controls.onRefresh([this] {
    const session::Session::PlanetInfo info  = m_session.planet();
    const bool                         ready = info.stand == session::Session::PlanetInfo::Stand::Ready;
    if(!info.error.empty())
      m_state->setText(QString::fromStdString(info.error));
    else if(info.stand == session::Session::PlanetInfo::Stand::Making)
      m_state->setText(tr("Making the planet…"));
    else if(ready)
      m_state->setText(tr("The floor gives way to the planet's own ground: %1 quads, %2 million triangles, %3 MB, made in %4 s. "
                          "Orbit out to see it whole.")
                           .arg(info.quads)
                           .arg(double(info.triangles) / 1e6, 0, 'f', 1)
                           .arg(double(info.meshBytes) / 1e6, 0, 'f', 0)
                           .arg(info.makeMs / 1000.0, 0, 'f', 1));
    else
      m_state->clear();
    m_state->setVisible(!m_state->text().isEmpty());
    const bool own = shown().planet.empty();
    m_fileHint->setVisible(!own);
    if(!own)
      m_fileHint->setText(
          tr("Its size, its sea and its land are the planet's own: %1 km in radius.").arg(shown().radiusKm, 0, 'g', 4));
    // the places listed for the planet that stands, not the last one's
    const bool listed = ready && m_spotsReady && !m_spotList.empty();
    m_spots->setEnabled(listed);
    m_go->setEnabled(listed);
    m_map->setEnabled(ready);
  });

  // ---- planted land: kept and saved, the plants' to draw
  m_land = section(tr("Land"), QStringLiteral("world.land"));
  form   = m_land->form();
  m_controls.slider(
      form, tr("Hills"),
      tr("How much the ground rolls, and how high it rises toward the horizon: 0 is flat. Where the figures stand it is always level"),
      kHills, [this] { return shown().relief; }, [this](double v) { change([v](Backdrop& b) { b.relief = v; }); });
  m_controls.action(
      form, tr("Arrangement"), tr("Other hills, and other places for every plant"), [] { return tr("Shuffle"); },
      [this] { change([](Backdrop& b) { b.seed = scene::nextBackdropSeed(b.seed); }); });

  // ---- what is planted on it (world_plants.cpp)
  addPlants(column);

  // ---- the bodies in a planet's sky
  m_bodies           = section(tr("Bodies"), QStringLiteral("world.bodies"));
  form               = m_bodies->form();
  QLabel* bodiesHint = hintLabel();
  bodiesHint->setText(
      tr("Moons and planets in its sky: spheres where they are, lit by the sun. Each has its phase from where the "
         "sun stands, goes dark in the planet's shadow, and darkens the ground when it passes before the sun."));
  form->addRow(bodiesHint);
  m_bodyRows = new QWidget;
  m_bodyForm = new QFormLayout(m_bodyRows);
  m_bodyForm->setContentsMargins(0, 0, 0, 0);
  form->addRow(m_bodyRows);
  m_addBody = new QPushButton(tr("Add a body"));
  m_addBody->setToolTip(tr("Another moon, to make your own"));
  connect(m_addBody, &QPushButton::clicked, this, [this] {
    change([](Backdrop& b) {
      // a new one stands a little round from the last, so it isn't hidden behind it
      constexpr double kApart = 50.0;
      BackdropBody     body;
      body.azimuthDeg = scene::wrapDegrees(BackdropBody::kDefaultAzimuthDeg + kApart * double(b.bodies.size()));
      b.bodies.push_back(body);
    });
  });
  form->addRow(m_addBody);
  m_fullSky = hintLabel();
  m_fullSky->setText(tr("A sky holds %1 bodies.").arg(Backdrop::kMostBodies));
  form->addRow(m_fullSky);
  m_controls.onRefresh([this] {
    const bool full = shown().bodies.size() >= Backdrop::kMostBodies;
    m_addBody->setVisible(!full);
    m_fullSky->setVisible(full);
  });

  // ---- the wind over a planet's water
  m_wind = section(tr("Wind"), QStringLiteral("world.wind"));
  form   = m_wind->form();
  m_controls.slider(
      form, tr("Wind"),
      tr("The sea's waves and the lakes' travel in it, each at the speed its length gives it: on or off, the wind's strength "
         "doesn't change them (Waves does). Nothing on the land sways yet"),
      kWind, [this] { return shown().wind; }, [this](double v) { change([v](Backdrop& b) { b.wind = v; }); });
  m_controls.slider(
      form, tr("Wind from"),
      tr("Where the wind blows from where the figures stand, as the sun's azimuth: the waves there go the other way"),
      kAround, [this] { return shown().windFrom; }, [this](double v) { change([v](Backdrop& b) { b.windFrom = v; }); },
      [this] { return shown().wind > 0.0; });
  QLabel* live = hintLabel();
  live->setText(tr("While the water moves the view stays live and the still doesn't refine. Set Wind to 0 for a refined still."));
  form->addRow(live);
  m_controls.onRefresh([this, live] { live->setVisible(shown().wind > 0.0); });

  // ---- the air and the wind over planted land
  m_air = section(tr("Air and wind"), QStringLiteral("world.air"));
  form  = m_air->form();
  m_controls.slider(
      form, tr("Distance haze"),
      tr("How much the air veils the land with distance, under the sky: the far woods and hills go pale and blue. Each metre "
         "of the land counts as this many metres of air; 1 is the air as it is"),
      kAir, [this] { return shown().air; }, [this](double v) { change([v](Backdrop& b) { b.air = v; }); });
  m_controls.slider(
      form, tr("Wind"),
      tr("The trees, saplings and bushes sway in it, gusts rolling across the woods. 20-30 km/h is a breeze in the treetops, "
         "60 a strong wind"),
      kWind, [this] { return shown().wind; }, [this](double v) { change([v](Backdrop& b) { b.wind = v; }); });
  m_controls.slider(
      form, tr("Wind from"), tr("Where the wind blows from, as the sun's azimuth: the trees lean away from it"),
      kAround, [this] { return shown().windFrom; }, [this](double v) { change([v](Backdrop& b) { b.windFrom = v; }); },
      [this] { return shown().wind > 0.0; });

  m_controls.onRefresh([this] {
    const Kind kind  = shown().kind;
    const bool land  = kind == Kind::Meadow || kind == Kind::Forest;
    const bool world = kind == Kind::Planet;
    m_planet->setVisible(world);
    m_land->setVisible(land);
    m_bodies->setVisible(world);
    m_wind->setVisible(world);
    m_air->setVisible(land);
  });
  column->addStretch();
  refresh();
}

const scene::Backdrop& WorldPanel::shown() const {
  return m_pending ? *m_pending : m_session.document().stage.backdrop;
}

void WorldPanel::change(const std::function<void(scene::Backdrop&)>& edit) {
  scene::Backdrop b = shown();
  edit(b);
  m_settle.stop();
  m_pending.reset();
  m_session.setBackdrop(b, gestureKind(), gestureMerge());
  refresh();
}

std::string WorldPanel::gestureKind() const {
  // the tab's own controls' gesture and its bodies', so each one's drag is a step of its own
  return std::format("backdrop #{}.{}", m_controls.gesture(), m_bodyControls.gesture());
}

doc::History::Merge WorldPanel::gestureMerge() const {
  return m_controls.held() && m_bodyControls.held() ? doc::History::Merge::Gesture : doc::History::Merge::Window;
}

void WorldPanel::changeLand(const std::function<void(scene::Backdrop&)>& edit) {
  scene::Backdrop b = shown();
  edit(b);
  m_pending = b;
  m_settle.start();
  m_controls.refresh();  // the other controls show it meanwhile
}

void WorldPanel::refresh() {
  if(m_builtBodies != shown().bodies.size())
    rebuildBodies();
  m_controls.refresh();
  m_bodyControls.refresh();
}

void WorldPanel::planetChanged() {
  // another planet made: the last one's places and its map are gone with it (the map drawn again whole)
  if(const uint64_t made = m_session.planet().made; made != m_madeShown) {
    m_madeShown  = made;
    m_spotsReady = false;
    m_spotsFor.reset();
    m_spotList.clear();
    const QSignalBlocker quiet(m_spots);
    m_spots->clear();
    if(m_mapDialog && made != 0)
      m_mapDialog->planetChanged();
  }
  askSpots();
  m_controls.refresh();
}

void WorldPanel::askSpots() {
  const session::Session::PlanetInfo info = m_session.planet();
  if(info.stand != session::Session::PlanetInfo::Stand::Ready || (m_spotsFor && *m_spotsFor == info.made))
    return;
  m_spotsFor   = info.made;
  m_spotsReady = false;
  QPointer<WorldPanel> alive(this);
  m_session.listPlanetSpots([alive, made = info.made](std::vector<world::Spot> spots) {
    if(!alive)
      return;
    // another planet was made meanwhile: its own are asked for
    if(alive->m_session.planet().made != made) {
      alive->m_spotsFor.reset();
      alive->askSpots();
      return;
    }
    alive->m_spotList   = std::move(spots);
    alive->m_spotsReady = true;
    const QSignalBlocker quiet(alive->m_spots);
    alive->m_spots->clear();
    for(const world::Spot& s : alive->m_spotList)
      alive->m_spots->addItem(QString::fromStdString(world::spotLabel(s)));
    alive->m_controls.refresh();
  });
}

void WorldPanel::rebuildBodies() {
  // the rows of the bodies there are, each its own form's
  while(QLayoutItem* item = m_bodyForm->takeAt(0)) {
    if(QWidget* w = item->widget())
      w->deleteLater();
    if(QLayout* l = item->layout())
      l->deleteLater();
    delete item;
  }
  m_bodyControls = Controls();
  m_builtBodies  = shown().bodies.size();
  for(size_t i = 0; i < m_builtBodies; ++i) {
    const auto body = [this, i]() -> const BackdropBody& {
      static const BackdropBody kNone;
      return i < shown().bodies.size() ? shown().bodies[i] : kNone;
    };
    const auto set = [this, i](auto edit) {
      return [this, i, edit](auto value) {
        change([&](Backdrop& b) {
          if(i < b.bodies.size())
            edit(b.bodies[i], value);
        });
      };
    };
    auto* header = new QWidget;
    auto* row    = new QHBoxLayout(header);
    row->setContentsMargins(0, 0, 0, 0);
    auto* name   = new QLabel;
    auto* remove = new QPushButton(tr("Remove"));
    remove->setToolTip(tr("Take it out of the sky"));
    connect(remove, &QPushButton::clicked, this, [this, i] {
      change([i](Backdrop& b) {
        if(i < b.bodies.size())
          b.bodies.erase(b.bodies.begin() + ptrdiff_t(i));
      });
    });
    row->addWidget(name, 1);
    row->addWidget(remove);
    m_bodyForm->addRow(header);
    m_bodyControls.onRefresh([name, body, i] {
      name->setText(tr("%1 %2, %3° across")
                        .arg(body().kind == BackdropBody::Kind::Gas ? tr("Giant") : tr("Moon"))
                        .arg(i + 1)
                        .arg(body().acrossDeg(), 0, 'f', 1));
    });
    m_bodyControls.buttons(
        m_bodyForm, {tr("Rock"), tr("Gas")},
        {tr("A moon or a rocky planet: dark plains among bright highlands"), tr("A gas giant: bands round it")}, 2,
        [body] { return int(body().kind); }, set([](BackdropBody& b, int kind) { b.kind = BackdropBody::Kind(kind); }));
    logSlider(
        m_bodyControls, m_bodyForm, tr("Radius"), tr("From its centre to its surface"), kBodyRadiusLog,
        [body] { return body().radiusKm; }, set([](BackdropBody& b, double v) { b.radiusKm = v; }));
    logSlider(
        m_bodyControls, m_bodyForm, tr("Distance"), tr("From the figures to its centre. Never nearer than twice its radius"),
        kBodyDistanceLog, [body] { return body().distanceKm; }, set([](BackdropBody& b, double v) { b.distanceKm = v; }));
    m_bodyControls.slider(
        m_bodyForm, tr("Azimuth"), tr("Where the figures see it, round them: 0 in front, 90 on their left, as the sun's"),
        kAround, [body] { return body().azimuthDeg; }, set([](BackdropBody& b, double v) { b.azimuthDeg = v; }));
    m_bodyControls.slider(
        m_bodyForm, tr("Elevation"), tr("How high the figures see it above the horizon; below it, it is on the planet's other side"),
        kUp, [body] { return body().elevationDeg; }, set([](BackdropBody& b, double v) { b.elevationDeg = v; }));
    m_bodyControls.color(
        m_bodyForm, tr("Colour"), tr("What it reflects"), [body] { return scene::linearFromSrgb(body().color); },
        set([](BackdropBody& b, glm::vec3 linear) { b.color = scene::srgbFromLinear(linear); }));
  }
}

void WorldPanel::openMap() {
  if(!m_mapDialog)
    m_mapDialog = new PlanetMapDialog(m_session, m_tell, this);
  m_mapDialog->show();
  m_mapDialog->raise();
  m_mapDialog->activateWindow();
}

void WorldPanel::exerciseWhenReady() {
  auto* timer  = new QTimer(this);
  auto  step   = std::make_shared<int>(0);
  auto  madeMs = std::make_shared<double>(0.0);
  auto  map    = std::make_shared<std::optional<world::PlanetMap>>();
  connect(timer, &QTimer::timeout, this, [this, timer, step, madeMs, map] {
    const session::Session::PlanetInfo info = m_session.planet();
    using Stand                             = session::Session::PlanetInfo::Stand;
    if(info.stand != Stand::Ready)
      return;  // being made, or not asked for yet
    switch(*step) {
      case 0:
        LOGI(
            "World: the planet stands: %.0f km in radius, made in %.0f ms; %u quads drawn, %.2f million triangles, %.0f MB of "
            "meshes\n",
            info.radiusKm, info.makeMs, info.quads, double(info.triangles) / 1e6, double(info.meshBytes) / 1e6);
        *madeMs = info.makeMs;
        askSpots();
        ++*step;
        break;
      case 1:
        if(!m_spotsReady)
          return;
        LOGI("World: Go to lists %zu places\n", m_spotList.size());
        if(m_spotList.size() < 2)
          LOGE("World: Go to lists no place but where the figures stand\n");
        else
          m_session.goToSpot(m_spotList.back());
        ++*step;
        break;
      case 2:
        if(!m_spotList.empty())
          m_session.goToSpot(m_spotList.front());
        m_session.drawPlanetMap({.width = kExerciseMapWidth, .height = kExerciseMapWidth / 2},
                                [map](world::PlanetMap drawn) { *map = std::move(drawn); });
        ++*step;
        break;
      case 3:
        if(!map->has_value())
          return;
        if(!(*map)->error.empty() || (*map)->rgb.size() != size_t(kExerciseMapWidth) * (kExerciseMapWidth / 2) * 3)
          LOGE("World: the map wasn't drawn: %s\n", (*map)->error.c_str());
        else
          LOGI("World: a map of the whole planet drawn, %.0f m a pixel\n", (*map)->metres);
        change(
            [](Backdrop& b) { b.bodies.push_back(BackdropBody{.azimuthDeg = 120.0, .kind = BackdropBody::Kind::Gas}); });
        LOGI("World: a body added, %zu in the sky\n", m_session.document().stage.backdrop.bodies.size());
        ++*step;
        break;
      case 4:
        change([](Backdrop& b) {
          b.bodies.pop_back();
          b.waves = kExerciseWaves;
        });
        if(m_session.planet().stand != Stand::Ready || m_session.planet().makeMs != *madeMs)
          LOGE("World: a body or the waves made the planet again\n");
        else
          LOGI("World: the body taken out and the sea calmed: nothing made again\n");
        ++*step;
        [[fallthrough]];
      default:
        timer->stop();
        timer->deleteLater();
    }
  });
  timer->start(kExercisePollMs);
}

}  // namespace fv::app
