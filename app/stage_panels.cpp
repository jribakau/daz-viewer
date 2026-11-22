#include "app/stage_panels.hpp"

#include "app/light_fields.hpp"
#include "app/light_presets.hpp"
#include "app/section.hpp"
#include "app/sky_controls.hpp"
#include "app/weather_controls.hpp"
#include "engine/scene/sun_dial.hpp"
#include "engine/session/session.hpp"

#include <QComboBox>
#include <QCoreApplication>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace fv::app {

namespace {
using scene::Ground;
using scene::Look;
using scene::Sun;
using scene::Surroundings;

// the sliders' ranges, the old app's (LightingPanel, LensControls, ExposurePanel)
const Range kEnvironmentIntensity{.min = 0.0, .max = 4.0, .step = 0.05};
const Range kDegreesAround{.min = -180.0, .max = 180.0, .step = 1.0, .decimals = 0, .unit = QStringLiteral("°")};
const Range kSunElevation{.min = -10.0, .max = 90.0, .step = 1.0, .decimals = 0, .unit = QStringLiteral("°")};
// under the physical sky the sun goes down through the twilight into the night (the old app's)
const Range kSkySunElevation{.min = -70.0, .max = 90.0, .step = 1.0, .decimals = 0, .unit = QStringLiteral("°")};
// the environments as the Light tab offers them, in the old app's order, and their names
using EnvironmentSource                                  = scene::Environment::Source;
constexpr std::array<EnvironmentSource, 5> kShownSources = {EnvironmentSource::Studio, EnvironmentSource::Sky,
                                                            EnvironmentSource::Image, EnvironmentSource::Plain,
                                                            EnvironmentSource::None};
const Range                                kSunIntensity{.min = 0.0, .max = 10.0, .step = 0.05};
// the sun's disk across, in degrees, to the softest sun's; most of the slider for the small ones
const Range kSunSize{.min = 0.0, .max = Sun::kMaxSoftness * Sun::kDiskDegreesPerSoftness, .step = 0.01, .unit = QStringLiteral("°"), .power = 2.0};
const Range kUnit{.min = 0.0, .max = 1.0, .step = 0.01};
// the floor's fade, in the scene's radii: 10 is far past any figure's shadow
const Range kGroundFade{.min = 0.0, .max = 10.0, .step = 0.1, .decimals = 1};
const Range kFocalLength{.min = 14.0, .max = 200.0, .step = 1.0, .decimals = 0, .unit = QStringLiteral("mm")};
// the exposure in stops, each twice the light
const Range kExposureStops{.min = -5.0, .max = 5.0, .step = 0.1, .decimals = 1};
// the least exposure read as stops: a file's 0 shows as the slider's darkest
constexpr double kLeastExposure = 1e-6;
// the lens's apertures, the old app's: whole stops from a fast portrait lens's to a landscape's
constexpr double kFStops[] = {1.2, 1.4, 2.0, 2.8, 4.0, 5.6, 8.0, 11.0, 16.0, 22.0};
// a fixed focus, metres: from a macro lens's nearest to across a field; most of the slider near
const Range kFocusDistance{.min = scene::Lens::kNearestFocusM, .max = 100.0, .step = 0.01, .unit = QStringLiteral("m"), .power = 3.0};
// the aperture's blades the old app offered, past a round one
constexpr int kBladeCounts[] = {5, 6, 7, 8, 9};
// a turn of the blades: past a fifth of a turn a five-bladed aperture looks as it did
const Range kBladeRotation{.min = 0.0, .max = 72.0, .step = 1.0, .decimals = 0, .unit = QStringLiteral("°")};
// the image's grade, the old app's sliders: white balance from a candle's to a blue sky's, kelvin
const Range kWhiteBalance{.min = 2000.0, .max = 10000.0, .step = 50.0, .decimals = 0, .unit = QStringLiteral("K")};
// the tint shown as a share of its reach either way (scene::Look::kMaxTint), as the old app showed it
constexpr double kTintShown = 100.0;
const Range      kTint{.min = -kTintShown, .max = kTintShown, .step = 1.0, .decimals = 0};
const Range      kContrast{.min = 0.5, .max = 1.5, .step = 0.01};
const Range      kSaturation{.min = 0.0, .max = 2.0, .step = 0.01};
const Range      kVibrance{.min = -1.0, .max = 1.0, .step = 0.01};
// past half, the corners go black
const Range kVignette{.min = 0.0, .max = 0.5, .step = 0.01};
// local exposure's lift and hold, and the star's share of the glow: 0 off to 1, the old app's steps
const Range kAmount{.min = 0.0, .max = 1.0, .step = 0.05};
// bloom's share of the light, to the most the renderer takes
const Range kBloom{.min = 0.0, .max = Look::kMostBloom, .step = 0.005, .decimals = 3};
// the light presets' buttons to a row, as wide as the panel's sliders keep it
constexpr int kPresetColumns = 3;
// how many of the scene's lights the Lights list shows before it scrolls: a rig's key, fill and rim and more
constexpr int kLightsRows = 9;
// where the last HDR image was chosen from, for the next (QSettings)
constexpr char kImageFolderKey[] = "light/imageFolder";
// the user's own light presets (QSettings: light_presets.hpp's JSON)
constexpr char kSavedPresetsKey[] = "light/presets";
// the light mix's reach either way, stops (the old app's MIX_STOPS): a sixteenth to sixteen times the light
const Range kMixStops{.min = -4.0, .max = 4.0, .step = 0.1, .decimals = 1, .unit = QStringLiteral("stops")};
// the light mix's groups as the Light tab names them, with what each holds (lightMix.ts MIX_LABELS, MIX_HINTS)
struct MixShown {
  const char* label;
  const char* tip;
};
constexpr MixShown kMixShown[scene::LightMix::kGroups] = {
    {QT_TRANSLATE_NOOP("LightPanel", "Sky"),
     QT_TRANSLATE_NOOP("LightPanel", "The environment: the studio, a plain colour or the HDRI. What is seen of it behind the scene follows.")},
    {QT_TRANSLATE_NOOP("LightPanel", "Sun"), QT_TRANSLATE_NOOP("LightPanel", "The sun's direct light")},
    {QT_TRANSLATE_NOOP("LightPanel", "Glowing surfaces"),
     QT_TRANSLATE_NOOP("LightPanel", "Every surface that gives light: bulbs, screens, candles, signs")},
    {QT_TRANSLATE_NOOP("LightPanel", "Lamps"),
     QT_TRANSLATE_NOOP("LightPanel", "The lights of the scene, unless a light is put in another group (its Mix group)")},
    {QT_TRANSLATE_NOOP("LightPanel", "Lamps 2"), QT_TRANSLATE_NOOP("LightPanel", "The lights put in the second lamp group")},
    {QT_TRANSLATE_NOOP("LightPanel", "Lamps 3"), QT_TRANSLATE_NOOP("LightPanel", "The lights put in the third lamp group")},
};
// the preset buttons of a group of presets, and of the user's, to a row
constexpr int kYoursColumns = 2;

// A panel's column of sections, and a Reset button under them that calls `reset`
QVBoxLayout* columnOf(QWidget* panel) {
  auto* column = new QVBoxLayout(panel);
  column->setContentsMargins(0, 0, 0, 0);
  return column;
}
QFormLayout* addSection(QVBoxLayout* column, const QString& title, const QString& id) {
  auto* section = new Section(title, id);
  column->addWidget(section);
  return section->form();
}
void addReset(QVBoxLayout* column, QWidget* panel, const QString& tip, std::function<void()> reset) {
  auto* button = new QPushButton(QObject::tr("Reset"));
  button->setToolTip(tip);
  QObject::connect(button, &QPushButton::clicked, panel, std::move(reset));
  auto* row = new QHBoxLayout;
  row->addStretch();
  row->addWidget(button);
  column->addLayout(row);
  column->addStretch();
}
}  // namespace

LightPanel::LightPanel(session::Session& session, QWidget* parent)
    : QWidget(parent)
    , m_session(session)
    , m_sampleImages(findSampleImages(QCoreApplication::applicationDirPath().toStdWString()))
    , m_presets(lightPresets(m_sampleImages)) {
  QVBoxLayout* column = columnOf(this);
  const auto   now    = [this]() -> const Surroundings& { return m_session.document().stage.surroundings; };
  // the surroundings with `edit` made, drawn and shown again: one undo step a gesture of the controls'
  // (a slider's drag, however long it pauses; a run of one control's steps, until they pause; each other
  // edit its own)
  const EditSurroundings editLight = [this](const std::function<void(Surroundings&)>& edit) {
    Surroundings surroundings = m_session.document().stage.surroundings;
    edit(surroundings);
    m_session.setSurroundings(surroundings, std::format("light #{}", m_controls.gesture()),
                              m_controls.held() ? doc::History::Merge::Gesture : doc::History::Merge::Window);
    m_controls.refresh();
  };
  // a setter of one part
  const auto change = [editLight](auto edit) {
    return [editLight, edit](auto value) { editLight([&](Surroundings& s) { edit(s, value); }); };
  };

  QFormLayout* presets = addSection(column, tr("Presets"), QStringLiteral("light.presets"));
  // the old app's, a row of buttons for each of its groups
  for(size_t first = 0; first < m_presets.size();) {
    const QString group = m_presets[first].group;
    size_t        end   = first;
    QStringList   labels, tips;
    for(; end < m_presets.size() && m_presets[end].group == group; ++end) {
      labels << m_presets[end].label;
      tips << m_presets[end].tip;
    }
    presets->addRow(new QLabel(group));
    m_controls.buttons(
        presets, labels, tips, kPresetColumns,
        [this, now, first, end] {
          for(size_t i = first; i < end; ++i)
            if(m_presets[i].lights(now()))
              return int(i - first);
          return -1;
        },
        [this, first](int i) { putOn(m_presets[first + size_t(i)]); });
    first = end;
  }
  // the user's own, and a button to save the light as one
  m_saved        = readSavedPresets(QSettings().value(kSavedPresetsKey).toByteArray());
  auto* yoursRow = new QHBoxLayout;
  yoursRow->addWidget(new QLabel(tr("Yours")), 1);
  auto* save = new QPushButton(tr("Save…"));
  save->setToolTip(tr("Keep the light as it is, as a preset of your own"));
  connect(save, &QPushButton::clicked, this, [this] { saveYours(); });
  yoursRow->addWidget(save);
  presets->addRow(yoursRow);
  m_yours     = new QWidget;
  m_yoursGrid = new QGridLayout(m_yours);
  m_yoursGrid->setContentsMargins(0, 0, 0, 0);
  presets->addRow(m_yours);
  // the one put on last, once the light has moved off it, offered back
  auto* changedRow = new QHBoxLayout;
  m_changed        = new QLabel;
  m_changed->setWordWrap(true);
  m_putBack = new QPushButton(tr("Put it back"));
  connect(m_putBack, &QPushButton::clicked, this, [this] {
    if(m_lastPut)
      putOn(*m_lastPut);
  });
  changedRow->addWidget(m_changed, 1);
  changedRow->addWidget(m_putBack);
  presets->addRow(changedRow);
  m_controls.onRefresh([this, now] {
    showYours();
    const bool moved = m_lastPut && !m_lastPut->lights(now());
    m_changed->setVisible(moved);
    m_putBack->setVisible(moved);
    if(moved)
      m_changed->setText(tr("Changed since %1.").arg(m_lastPut->label));
  });
  refreshYours();

  // the scene's lights: added here, chosen in the list, edited below it
  QFormLayout* lights = addSection(column, tr("Lights"), QStringLiteral("light.lights"));
  auto*        addRow = new QHBoxLayout;
  addRow->addWidget(new QLabel(tr("Add")));
  using Type = scene::Light::Type;
  for(const auto& [label, type] : {std::pair(tr("Point"), Type::Point), std::pair(tr("Spot"), Type::Spot),
                                   std::pair(tr("Directional"), Type::Directional)}) {
    auto* button = new QPushButton(label);
    button->setToolTip(tr("A light above what the view looks at, aimed at it"));
    connect(button, &QPushButton::clicked, this, [this, type] { m_session.addLight(type); });
    addRow->addWidget(button);
  }
  lights->addRow(addRow);
  m_lights = new QListWidget;
  m_lights->setToolTip(tr("The scene's lights: choose one to edit it here, as in the Scene tab"));
  m_lights->setMaximumHeight(m_lights->fontMetrics().height() * kLightsRows);
  lights->addRow(m_lights);
  connect(m_lights, &QListWidget::currentRowChanged, this, [this](int row) {
    if(row >= 0 && size_t(row) < m_listedLights.size())
      m_session.setSelected(m_listedLights[size_t(row)]);
  });
  m_lightHint = new QLabel(tr("Choose a light, or add one: it is a prop of the scene, moved in the Scene tab."));
  m_lightHint->setWordWrap(true);
  lights->addRow(m_lightHint);
  addLightFields(m_controls, lights, m_session, [this] {
    const doc::Prop* prop = m_session.document().scene->find(m_session.selected());
    return prop && prop->kind == doc::Prop::Kind::Light ? prop->id : 0u;
  });

  using Source             = scene::Environment::Source;
  QFormLayout* environment = addSection(column, tr("Environment"), QStringLiteral("light.environment"));
  const auto   lit         = [now] {
    return now().environment.source == Source::Studio || now().environment.source == Source::Image;
  };
  m_controls.choice(
      environment, tr("Light"),
      tr("What lights the scene from all round: the studio, a room of soft light; the physical sky, its light and colour "
         "following the sun by the time of day under Sun; an HDR image of a place; one colour from every side; or "
         "nothing, the sun alone."),
      {tr("Studio"), tr("Physical sky"), tr("HDR image"), tr("Plain colour"), tr("None")},
      [now] { return int(std::ranges::find(kShownSources, now().environment.source) - kShownSources.begin()); },
      [this, change](int i) {
        const Source source = kShownSources[size_t(i)];
        if(source == Source::Image && m_session.document().stage.surroundings.environment.image.empty())
          chooseImage();  // none loaded yet
        else
          change([](Surroundings& s, Source to) { s.environment.source = to; })(source);
      });
  m_controls.action(
      environment, tr("Image"),
      tr("An HDR image (.hdr) of the light round a place, which lights the scene from every side as the studio does, "
         "its sun as bright as it was"),
      [now] {
        const std::filesystem::path& image = now().environment.image;
        return image.empty() ? tr("Load…") : QString::fromStdWString(image.filename().wstring());
      },
      [this] { chooseImage(); });
  // the samples' HDRIs, every one under the samples folder as the old app's picker offered them; an image
  // of none of them by its own name, after them
  const std::vector<std::filesystem::path> samples =
      sampleImagesIn(m_sampleImages.empty() ? std::filesystem::path() : m_sampleImages.parent_path());
  auto* sampleBox = new QComboBox;
  for(const std::filesystem::path& sample : samples)
    sampleBox->addItem(QString::fromStdWString(sample.filename().wstring()), QString::fromStdWString(sample.wstring()));
  sampleBox->setToolTip(tr("The HDR images that come with Figure Viewer, a place's light each"));
  environment->addRow(tr("Samples"), sampleBox);
  environment->labelForField(sampleBox)->setToolTip(sampleBox->toolTip());
  const int samplesRow = environment->rowCount() - 1;
  connect(sampleBox, &QComboBox::activated, this, [this, samples](int i) {
    if(size_t(i) >= samples.size())
      return;  // the image loaded, which isn't one of them
    Surroundings surroundings       = m_session.document().stage.surroundings;
    surroundings.environment.source = Source::Image;
    surroundings.environment.image  = samples[size_t(i)];
    m_session.setSurroundings(surroundings);  // drawn once it is read: the session calls back
    m_controls.refresh();
  });
  m_controls.onRefresh([environment, samplesRow, sampleBox, samples, now] {
    const QSignalBlocker         quiet(sampleBox);
    const std::filesystem::path& image = now().environment.image;
    const bool                   shown = now().environment.source == Source::Image && !image.empty();
    const auto                   found = std::ranges::find(samples, image);
    // the one past the samples is the image loaded that isn't one of them
    while(sampleBox->count() > int(samples.size()))
      sampleBox->removeItem(sampleBox->count() - 1);
    if(shown && found == samples.end())
      sampleBox->addItem(QString::fromStdWString(image.filename().wstring()), QString::fromStdWString(image.wstring()));
    sampleBox->setCurrentIndex(!shown                 ? -1 :
                               found != samples.end() ? int(found - samples.begin()) :
                                                        int(samples.size()));
    environment->setRowVisible(samplesRow, !samples.empty() || shown);
  });
  m_controls.color(
      environment, tr("Colour"), tr("The plain environment's colour"), [now] { return now().environment.plainColor; },
      change([](Surroundings& s, glm::vec3 c) { s.environment.plainColor = c; }),
      [now] { return now().environment.source == Source::Plain; });
  // the physical sky's air and clouds (app/sky_controls.cpp)
  addSkyRows(m_controls, environment, now, editLight);
  m_controls.slider(
      environment, tr("Intensity"), tr("The environment's light, 1 as it is"), kEnvironmentIntensity,
      [now] { return double(now().environment.intensity); },
      change([](Surroundings& s, double v) { s.environment.intensity = float(v); }),
      [now] { return now().environment.source != Source::None; });
  m_controls.slider(
      environment, tr("Rotation"), tr("The environment turned about the vertical"), kDegreesAround,
      [now] { return double(now().environment.rotationDeg); },
      change([](Surroundings& s, double v) { s.environment.rotationDeg = float(v); }), lit);

  QFormLayout* sun   = addSection(column, tr("Sun"), QStringLiteral("light.sun"));
  const auto   sunOn = [now] { return now().sun.on; };
  const auto   sky   = [now] { return underSky(now()); };
  // the sun's own light, its colour and size, where the physical sky doesn't set them; its place where it
  // shines, or under the sky, where it sets the sky's light whether it shines or not
  const auto ownSun = [now, sky] { return now().sun.on && !sky(); };
  const auto placed = [now, sky] { return now().sun.on || sky(); };
  m_controls.toggle(sun, tr("Sunlight"), tr("The sun's direct light and its shadows. Off, the environment alone lights the scene."),
                    sunOn, change([](Surroundings& s, bool on) { s.sun.on = on; }));
  // the dial, and the physical sky's clock, moon and night (app/sky_controls.cpp)
  addSunClockRows(m_controls, sun, now, editLight, [this] {
    const scene::CameraView& view = m_session.document().stage.view;
    return scene::viewAzimuth(view.eye, view.target);
  });
  m_controls.slider(
      sun, tr("Azimuth"), tr("Round the figure: 0 in front of it, 90 on its left (the picture's right from the front)"),
      kDegreesAround, [now] { return double(now().sun.azimuthDeg); },
      change([](Surroundings& s, double v) { s.sun.azimuthDeg = float(v); }), placed);
  m_controls.slider(
      sun, tr("Elevation"), tr("Above the horizon"), kSunElevation, [now] { return double(now().sun.elevationDeg); },
      change([](Surroundings& s, double v) { s.sun.elevationDeg = float(v); }), sunOn);
  const int ownElevationRow = sun->rowCount() - 1;
  m_controls.slider(
      sun, tr("Elevation"), tr("Above the horizon; below it, only the sky's twilight is left, then the night"),
      kSkySunElevation, [now] { return double(now().sun.elevationDeg); },
      change([](Surroundings& s, double v) { s.sun.elevationDeg = float(v); }));
  const int skyElevationRow = sun->rowCount() - 1;
  m_controls.onRefresh([sun, ownElevationRow, skyElevationRow, sky] {
    sun->setRowVisible(ownElevationRow, !sky());
    sun->setRowVisible(skyElevationRow, sky());
  });
  m_controls.slider(
      sun, tr("Intensity"),
      tr("The sun's light on a surface facing it. Under the physical sky, at 2.2 the sun is the one the atmosphere gives, in "
         "step with the sky; other values make it stronger or weaker than the sky would"),
      kSunIntensity, [now] { return double(now().sun.intensity); },
      change([](Surroundings& s, double v) { s.sun.intensity = float(v); }), sunOn);
  m_controls.color(
      sun, tr("Colour"), tr("The sun's colour; the physical sky sets its own, the atmosphere's"),
      [now] { return now().sun.color; }, change([](Surroundings& s, glm::vec3 c) { s.sun.color = c; }), ownSun);
  addTemperatureChoice(
      m_controls, sun, [now] { return now().sun.color; }, change([](Surroundings& s, glm::vec3 c) { s.sun.color = c; }), ownSun);
  m_controls.slider(
      sun, tr("Size"),
      tr("How wide the light is, seen from the figure, which sets how soft its shadows are: the real sun is 0.53°, a "
         "softbox at arm's length 20-30°. The physical sky sets its own"),
      kSunSize, [now] { return double(now().sun.softness * Sun::kDiskDegreesPerSoftness); },
      change([](Surroundings& s, double v) { s.sun.softness = float(v / Sun::kDiskDegreesPerSoftness); }), ownSun);
  auto* skySun = new QLabel(tr("The sky sets the sun's colour and size: the atmosphere's, warmer and dimmer as it sets."));
  skySun->setWordWrap(true);
  skySun->setForegroundRole(QPalette::PlaceholderText);
  sun->addRow(skySun);
  const int skySunRow = sun->rowCount() - 1;
  m_controls.onRefresh([sun, skySunRow, now, sky] { sun->setRowVisible(skySunRow, sky() && now().sun.on); });

  using Background        = scene::Environment::Background;
  QFormLayout* background = addSection(column, tr("Background"), QStringLiteral("light.background"));
  m_controls.choice(
      background, tr("Shows"),
      tr("What is seen where nothing is hit: the environment as it lights the scene, the studio blurred, or a "
         "colour. It lights nothing either way."),
      {tr("Environment"), tr("Blurred"), tr("Colour")}, [now] { return int(now().environment.background); },
      change([](Surroundings& s, int i) { s.environment.background = Background(i); }));
  m_controls.slider(
      background, tr("Blur"), tr("How blurred the environment is behind the scene"), kUnit,
      [now] { return double(now().environment.blur); },
      change([](Surroundings& s, double v) { s.environment.blur = float(v); }),
      [now, lit] { return now().environment.background == Background::Blurred && lit(); });
  m_controls.color(
      background, tr("Colour"), tr("The background's colour"), [now] { return now().environment.backgroundColor; },
      change([](Surroundings& s, glm::vec3 c) { s.environment.backgroundColor = c; }),
      [now] { return now().environment.background == Background::Color; });

  QFormLayout* ground   = addSection(column, tr("Ground"), QStringLiteral("light.ground"));
  const auto   groundOn = [now] { return floorShown(now()); };  // the floor seen: on its own, or under water
  // what is under the figures, and the water on the floor or over it (app/weather_controls.cpp)
  addGroundRows(m_controls, ground, now, editLight);
  m_controls.color(
      ground, tr("Colour"), tr("The floor's colour"), [now] { return now().ground.color; },
      change([](Surroundings& s, glm::vec3 c) { s.ground.color = c; }), groundOn);
  m_controls.slider(
      ground, tr("Roughness"), tr("0 is a mirror, 1 a matte floor"), kUnit,
      [now] { return double(now().ground.roughness); },
      change([](Surroundings& s, double v) { s.ground.roughness = float(v); }), groundOn);
  m_controls.slider(
      ground, tr("Fade"), tr("How far the floor reaches before it fades out, in the scene's radii; 0 is endless"), kGroundFade,
      [now] { return double(now().ground.fade); }, change([](Surroundings& s, double v) { s.ground.fade = float(v); }), groundOn);

  // the light mix: each group as a whole; a lamp group past the first once a light is in it
  QFormLayout* mix = addSection(column, tr("Light mix"), QStringLiteral("light.mix"));
  auto*        mixHint =
      new QLabel(tr("Each group of lights as a whole: off, brighter or dimmer by stops, or tinted. One stop doubles the light."));
  mixHint->setWordWrap(true);
  mix->addRow(mixHint);
  using Group = scene::LightMix::Group;
  for(size_t g = 0; g < scene::LightMix::kGroups; ++g) {
    const Group group = Group(g);
    const auto  level = [now, group]() -> const scene::MixLevel& { return now().mix[group]; };
    // a lamp group past the first shows once a light is in it, or it isn't as lit
    const auto shown = [this, level, g] {
      if(g <= size_t(Group::Lamps) || !level().neutral())
        return true;
      const uint8_t lamp = uint8_t(g - size_t(Group::Lamps));
      return std::ranges::any_of(m_session.document().scene->props,
                                 [lamp](const doc::Prop& p) { return p.light && p.light->group == lamp; });
    };
    const auto onlyWhileShown = [this, mix, shown] {
      const int row = mix->rowCount() - 1;
      m_controls.onRefresh([mix, row, shown] { mix->setRowVisible(row, shown()); });
    };
    m_controls.toggle(
        mix, tr(kMixShown[g].label), tr(kMixShown[g].tip), [level] { return level().on; },
        change([group](Surroundings& s, bool on) { s.mix[group].on = on; }));
    onlyWhileShown();
    m_controls.slider(
        mix, tr("Strength"), tr("How many stops brighter or dimmer this group's light is than as it was lit: +1 is twice, -1 half"),
        kMixStops, [level] { return double(level().stops); },
        change([group](Surroundings& s, double v) { s.mix[group].stops = float(v); }), [level] { return level().on; });
    onlyWhileShown();
    m_controls.color(
        mix, tr("Tint"), tr("The colour this group's light is multiplied by"), [level] { return level().tint; },
        change([group](Surroundings& s, glm::vec3 c) { s.mix[group].tint = c; }), [level] { return level().on; });
    onlyWhileShown();
    addTemperatureChoice(
        m_controls, mix, [level] { return level().tint; },
        change([group](Surroundings& s, glm::vec3 c) { s.mix[group].tint = c; }), [level] { return level().on; });
    onlyWhileShown();
  }
  auto* neutral = new QPushButton(tr("Reset the mix"));
  neutral->setToolTip(tr("Every group as it is lit"));
  connect(neutral, &QPushButton::clicked, this, [this, reset = change([](Surroundings& s, bool) { s.mix = {}; })](bool on) {
    m_controls.newGesture();  // a step of its own, not the last drag's
    reset(on);
  });
  mix->addRow(QString(), neutral);
  m_controls.onRefresh([neutral, now] { neutral->setEnabled(!now().mix.neutral()); });

  // the haze and the rain in the air (app/weather_controls.cpp)
  addWeatherSections(m_controls, column, now, editLight);

  addReset(column, this, tr("The light as it starts"), [this] {
    m_controls.newGesture();
    m_session.setSurroundings({}, std::format("light #{}", m_controls.gesture()), doc::History::Merge::Gesture);
    m_controls.refresh();
  });
  refresh();
}

void LightPanel::refresh() {
  refreshLights();
  m_controls.refresh();
}

void LightPanel::putOn(const LightPreset& preset) {
  m_lastPut = preset;
  m_controls.newGesture();
  m_session.setSurroundings(preset.on(m_session.document().stage.surroundings),
                            std::format("light #{}", m_controls.gesture()), doc::History::Merge::Gesture);
  refresh();
}

void LightPanel::saveYours() {
  const Surroundings& now = m_session.document().stage.surroundings;
  // a saved one's own name, to save over it; after one of the old app's, the user's version of it
  QString offered = tr("Light %1").arg(m_saved.size() + 1);
  if(const auto mine = std::ranges::find_if(m_saved, [&](const SavedLightPreset& p) { return p.preset().lights(now); });
     mine != m_saved.end())
    offered = mine->name;
  else if(m_lastPut)
    offered = tr("My %1").arg(m_lastPut->label.toLower());
  bool ok = false;
  const QString name = QInputDialog::getText(this, tr("Save the light"), tr("Name"), QLineEdit::Normal, offered, &ok).trimmed();
  if(!ok || name.isEmpty())
    return;
  const SavedLightPreset saved{.name = name, .environment = now.environment, .sun = now.sun, .sky = now.sky};
  m_saved = withSaved(std::move(m_saved), saved);
  QSettings().setValue(kSavedPresetsKey, writeSavedPresets(m_saved));
  m_lastPut = saved.preset();
  refreshYours();
  m_controls.refresh();
}

void LightPanel::refreshYours() {
  while(QLayoutItem* item = m_yoursGrid->takeAt(0)) {
    delete item->widget();
    delete item;
  }
  for(size_t i = 0; i < m_saved.size(); ++i) {
    const SavedLightPreset& saved = m_saved[i];
    auto*                   cell  = new QWidget;
    auto*                   row   = new QHBoxLayout(cell);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);
    auto* button = new QPushButton(saved.name);
    button->setCheckable(true);
    button->setToolTip(tr("Put on %1, a preset of yours").arg(saved.name));
    connect(button, &QPushButton::clicked, this, [this, i] { putOn(m_saved[i].preset()); });
    auto* drop = new QToolButton;
    drop->setText(QStringLiteral("×"));
    drop->setToolTip(tr("Delete %1").arg(saved.name));
    connect(drop, &QToolButton::clicked, this, [this, i] {
      const QString name = m_saved[i].name;
      if(QMessageBox::question(this, tr("Delete a preset"), tr("Delete your light preset %1?").arg(name)) != QMessageBox::Yes)
        return;
      m_saved.erase(m_saved.begin() + std::ptrdiff_t(i));
      QSettings().setValue(kSavedPresetsKey, writeSavedPresets(m_saved));
      if(m_lastPut && m_lastPut->label == name)
        m_lastPut.reset();
      refreshYours();
      m_controls.refresh();
    });
    row->addWidget(button, 1);
    row->addWidget(drop);
    m_yoursGrid->addWidget(cell, int(i) / kYoursColumns, int(i) % kYoursColumns);
  }
  m_yours->setVisible(!m_saved.empty());
}

void LightPanel::showYours() {
  // each the cell of its place in the grid, its button first
  for(size_t i = 0; i < m_saved.size(); ++i)
    if(QLayoutItem* cell = m_yoursGrid->itemAtPosition(int(i) / kYoursColumns, int(i) % kYoursColumns); cell && cell->widget())
      if(auto* button = cell->widget()->findChild<QPushButton*>()) {
        const QSignalBlocker quiet(button);
        button->setChecked(m_saved[i].preset().lights(m_session.document().stage.surroundings));
      }
}

void LightPanel::refreshLights() {
  const doc::Scene&     scene = *m_session.document().scene;
  std::vector<uint32_t> listed;
  for(const doc::Prop& prop : scene.props)
    if(prop.kind == doc::Prop::Kind::Light)
      listed.push_back(prop.id);
  QStringList names;
  for(const uint32_t id : listed)
    names << QString::fromStdString(scene.find(id)->name);
  const QSignalBlocker quiet(m_lights);
  // made again only when its lights are others: it may be the list a row was just chosen in
  bool same = listed == m_listedLights && m_lights->count() == names.size();
  for(int i = 0; same && i < names.size(); ++i)
    same = m_lights->item(i)->text() == names[i];
  if(!same) {
    m_listedLights = listed;
    m_lights->clear();
    m_lights->addItems(names);
  }
  const auto chosen = std::ranges::find(listed, m_session.selected());
  m_lights->setCurrentRow(chosen == listed.end() ? -1 : int(chosen - listed.begin()));
  m_lights->setVisible(!listed.empty());
  m_lightHint->setVisible(chosen == listed.end());
}

void LightPanel::chooseImage() {
  const std::filesystem::path& loaded = m_session.document().stage.surroundings.environment.image;
  QSettings                    settings;
  const QString start = !loaded.empty() ?
                            QString::fromStdWString(loaded.parent_path().wstring()) :
                            settings.value(kImageFolderKey, QString::fromStdWString(m_sampleImages.wstring())).toString();
  const QString chosen =
      QFileDialog::getOpenFileName(this, tr("Light the scene with an HDR image"), start, tr("Radiance HDR (*.hdr)"));
  if(!chosen.isEmpty()) {
    settings.setValue(kImageFolderKey, QFileInfo(chosen).absolutePath());
    Surroundings surroundings       = m_session.document().stage.surroundings;
    surroundings.environment.source = scene::Environment::Source::Image;
    surroundings.environment.image  = std::filesystem::path(chosen.toStdWString());
    m_session.setSurroundings(surroundings);  // drawn once it is read: the session calls back
  }
  m_controls.refresh();  // a choice of Image with none chosen goes back
}

CameraPanel::CameraPanel(session::Session& session, std::function<scene::CloudReading()> cloudReading, QWidget* parent)
    : QWidget(parent)
    , m_session(session) {
  QVBoxLayout* column  = columnOf(this);
  const auto   look    = [this]() -> const Look& { return m_session.document().stage.look; };
  const auto   setLook = [this](auto edit) {
    return [this, edit](auto value) {
      Look changed = m_session.document().stage.look;
      edit(changed, value);
      m_session.setLook(changed);
      m_controls.refresh();
    };
  };

  using Lens         = scene::Lens;
  const auto lensNow = [this]() -> const Lens& { return m_session.document().stage.view.lens; };
  const auto setLens = [this](auto edit) {
    return [this, edit](auto value) {
      Lens changed = m_session.document().stage.view.lens;
      edit(changed, value);
      m_session.setLens(changed);
      m_controls.refresh();
    };
  };
  // what the view looks through: the free view, or a camera prop, which its moves then move
  QFormLayout* looking = addSection(column, tr("Look through"), QStringLiteral("camera.look"));
  m_looks              = new QComboBox;
  m_looks->setToolTip(
      tr("The free view orbits on its own; looking through a camera, orbiting moves that camera unless it is "
         "locked, and the lens below is its (0 goes to the next camera)"));
  looking->addRow(m_looks);
  connect(m_looks, &QComboBox::activated, this, [this](int i) { m_session.lookThrough(m_looks->itemData(i).toUInt()); });
  const auto viewCamera = [this]() -> const doc::Prop* {
    const doc::Prop* prop = m_session.document().scene->find(m_session.viewCamera());
    return prop && prop->camera ? prop : nullptr;
  };
  m_controls.toggle(
      looking, tr("Locked"), tr("Orbiting, panning and zooming while looking through a locked camera don't move it"),
      [viewCamera] { return viewCamera() && viewCamera()->camera->locked; },
      [this, viewCamera](bool locked) {
        if(const doc::Prop* prop = viewCamera()) {
          doc::PropCamera camera = *prop->camera;
          camera.locked          = locked;
          m_session.setCamera(prop->id, camera);
        }
      },
      [viewCamera] { return viewCamera() != nullptr; });
  auto* fromView = new QPushButton(tr("Camera from view"));
  fromView->setToolTip(tr("Place a camera where the view is, to come back to it or render from it"));
  connect(fromView, &QPushButton::clicked, this, [this] { m_session.addCamera(); });
  looking->addRow(QString(), fromView);

  QFormLayout* lens = addSection(column, tr("Lens"), QStringLiteral("camera.lens"));
  m_controls.slider(
      lens, tr("Focal length"),
      tr("As a 35 mm camera's: 24 a wide angle, 50 a normal lens, 85 a portrait lens. The camera stays where it "
         "stands."),
      kFocalLength, [lensNow] { return double(lensNow().focalLengthMm); },
      setLens([](Lens& l, double mm) { l.focalLengthMm = float(mm); }));
  QStringList stops;
  for(const double stop : kFStops)
    stops << QStringLiteral("f/%1").arg(stop);
  m_controls.choice(
      lens, tr("Aperture"),
      tr("The f-number: each stop lower (wider) blurs more of what is out of focus, where depth of field is on"), stops,
      [lensNow] {
        // the stop nearest the lens's, which a file may give between them
        const auto nearest =
            std::ranges::min_element(kFStops, {}, [&](double s) { return std::abs(std::log(s / lensNow().fStop)); });
        return int(nearest - std::begin(kFStops));
      },
      setLens([](Lens& l, int i) { l.fStop = float(kFStops[size_t(i)]); }));

  QFormLayout* depth = addSection(column, tr("Depth of field"), QStringLiteral("camera.depthOfField"));
  const auto   dof   = [lensNow] { return lensNow().depthOfField; };
  m_controls.toggle(depth, tr("Depth of field"),
                    tr("Out of focus in front of the focus and behind it, as the lens's aperture has it. Off, all is sharp."),
                    dof, setLens([](Lens& l, bool on) { l.depthOfField = on; }));
  m_controls.choice(
      depth, tr("Focus on"),
      tr("The orbit target, which stays in focus as the view turns about it, or a fixed distance from the camera"),
      {tr("Orbit target"), tr("Fixed distance")}, [lensNow] { return int(lensNow().focus); },
      setLens([](Lens& l, int i) { l.focus = Lens::Focus(i); }), dof);
  m_controls.slider(
      depth, tr("Distance"), tr("How far from the camera the focus is, along the view"), kFocusDistance,
      [lensNow] { return double(lensNow().focusDistanceM); },
      setLens([](Lens& l, double m) { l.focusDistanceM = float(m); }),
      [lensNow, dof] { return dof() && lensNow().focus == Lens::Focus::Distance; });
  QStringList bladeChoices{tr("Round")};
  for(const int blades : kBladeCounts)
    bladeChoices << tr("%1 blades").arg(blades);
  // the blades shape the bokeh, and bloom's star without depth of field too
  const auto shaped = [dof, look] { return dof() || (look().bloom > 0.0f && look().bloomStar > 0.0f); };
  m_controls.choice(
      depth, tr("Blades"), tr("The aperture's shape, which out-of-focus highlights take, and bloom's star its spikes"), bladeChoices,
      [lensNow] {
        const auto found = std::ranges::find(kBladeCounts, lensNow().blades);
        return found == std::end(kBladeCounts) ? 0 : 1 + int(found - std::begin(kBladeCounts));
      },
      setLens([](Lens& l, int i) { l.blades = i == 0 ? 0 : kBladeCounts[size_t(i - 1)]; }), shaped);
  m_controls.slider(
      depth, tr("Blade rotation"), tr("The aperture's turn: where its corners point"), kBladeRotation,
      [lensNow] { return double(lensNow().bladeRotationDeg); },
      setLens([](Lens& l, double deg) { l.bladeRotationDeg = float(deg); }),
      [lensNow, shaped] { return shaped() && lensNow().blades > 0; });

  QFormLayout* exposure = addSection(column, tr("Exposure"), QStringLiteral("camera.exposure"));
  m_controls.slider(
      exposure, tr("Exposure"), tr("In stops: +1 takes twice the light. The still isn't traced again, only developed."),
      kExposureStops, [look] { return std::log2(std::max(double(look().exposure), kLeastExposure)); },
      setLook([](Look& l, double stops) { l.exposure = float(std::exp2(stops)); }));
  m_controls.choice(
      exposure, tr("Tone map"),
      tr("How the light's range is fitted to the screen's. Khronos PBR Neutral shows a base colour as it is and "
         "compresses only highlights; ACES rolls highlights off a channel at a time, as film, which turns bright skin "
         "salmon."),
      {tr("Khronos PBR Neutral"), tr("ACES")}, [look] { return int(look().toneMap); },
      setLook([](Look& l, int i) { l.toneMap = Look::ToneMap(i); }));
  // under the physical sky the camera meters its light (the old app's exposureFollowsSun): kept with the
  // sky, set here as the old app's Exposure section set it
  const auto lit = [this] { return m_session.document().stage.surroundings; };
  m_controls.toggle(
      exposure, tr("Follow the sky"),
      tr("Under the physical sky, the exposure opens up as the light goes (the sun going down, or off, the clouds over it), and "
         "the Exposure slider is set on top of that"),
      [lit] { return lit().sky.exposureFollowsSun; },
      [this](bool on) {
        Surroundings surroundings           = m_session.document().stage.surroundings;
        surroundings.sky.exposureFollowsSun = on;
        m_session.setSurroundings(surroundings);
        m_controls.refresh();
      },
      [lit] { return underSky(lit()); });
  // what the metering adds on top of the Exposure slider: for the sun's height, the sky behind, the clouds
  addSkyMeterHint(
      m_controls, exposure, [this]() -> const Surroundings& { return m_session.document().stage.surroundings; },
      std::move(cloudReading));

  QFormLayout* image = addSection(column, tr("Image"), QStringLiteral("camera.image"));
  m_controls.slider(
      image, tr("White balance"),
      tr("The colour of light the camera takes for white: below the light's own the picture goes cooler, above it "
         "warmer. 6500 K leaves it as it is; about 4000 K takes some of a sunset's orange out, 2000 K a sodium street "
         "lamp's."),
      kWhiteBalance, [look] { return double(look().whiteBalanceK); },
      setLook([](Look& l, double kelvin) { l.whiteBalanceK = float(kelvin); }));
  m_controls.slider(
      image, tr("Tint"), tr("Green (-) to magenta (+), across the white balance"), kTint,
      [look] { return double(look().tint / Look::kMaxTint) * kTintShown; },
      setLook([](Look& l, double shown) { l.tint = float(shown / kTintShown) * Look::kMaxTint; }));
  m_controls.slider(
      image, tr("Contrast"), tr("About mid grey, after the tone map: 1 as it is"), kContrast,
      [look] { return double(look().contrast); }, setLook([](Look& l, double v) { l.contrast = float(v); }));
  m_controls.slider(
      image, tr("Lift shadows"),
      tr("Local exposure: dark regions of the frame brought up toward mid grey, each as a whole, as a photographer "
         "dodges a print, so a figure in a dark room reads without the lamp beside her blowing out. A region ends "
         "where the light jumps, so no halo forms round an edge, and its texture keeps its contrast; mid-tones stay. "
         "Lifted shadows show their noise more. 0 is off."),
      kAmount, [look] { return double(look().liftShadows); }, setLook([](Look& l, double v) { l.liftShadows = float(v); }));
  m_controls.slider(
      image, tr("Hold highlights"),
      tr("Local exposure: bright regions of the frame brought down toward mid grey, each as a whole, as a photographer "
         "burns in a print: a lit wall, a window, a lamp's shade. Mid-tones stay. 0 is off."),
      kAmount, [look] { return double(look().holdHighlights); },
      setLook([](Look& l, double v) { l.holdHighlights = float(v); }));
  m_controls.slider(
      image, tr("Saturation"), tr("0 is black and white, 1 as it is. Each colour keeps its brightness."), kSaturation,
      [look] { return double(look().saturation); }, setLook([](Look& l, double v) { l.saturation = float(v); }));
  m_controls.slider(
      image, tr("Vibrance"),
      tr("Saturates muted colours more than ones already strong, so skin doesn't go orange: + more colour, - less"),
      kVibrance, [look] { return double(look().vibrance); }, setLook([](Look& l, double v) { l.vibrance = float(v); }));
  m_controls.slider(
      image, tr("Vignette"), tr("How much the corners darken, as an old lens's do: of the frame, when there is one"),
      kVignette, [look] { return double(look().vignette); }, setLook([](Look& l, double v) { l.vignette = float(v); }));
  m_controls.slider(
      image, tr("Bloom"),
      tr("A glow round bright light, as a lens's glass scatters it: the share of the frame's light it moves into the "
         "glow, so a lamp seen head-on glows strongly and the rest of the frame barely changes. 0 is off."),
      kBloom, [look] { return double(look().bloom); }, setLook([](Look& l, double v) { l.bloom = float(v); }));
  m_controls.slider(
      image, tr("Star"),
      tr("Of the glow, the share drawn as spikes across the aperture's blades (Depth of field › Blades): as many "
         "spikes as blades when even, twice as many when odd. None with a round aperture."),
      kAmount, [look] { return double(look().bloomStar); }, setLook([](Look& l, double v) { l.bloomStar = float(v); }),
      [look] { return look().bloom > 0.0f; });

  addReset(column, this, tr("The lens, the exposure and the image as they start"), [this] {
    m_session.setLook({});
    m_session.setLens({});
    m_controls.refresh();
  });
  refresh();
}

void CameraPanel::refresh() {
  const QSignalBlocker quiet(m_looks);
  // listed again only when the cameras are others: every edit's tick is a document change
  std::vector<std::pair<QString, uint32_t>> looks{{tr("Perspective (free view)"), 0u}};
  for(const doc::Prop& prop : m_session.document().scene->props)
    if(prop.camera)
      looks.emplace_back(prop.camera->locked ? tr("%1 (locked)").arg(QString::fromStdString(prop.name)) :
                                               QString::fromStdString(prop.name),
                         prop.id);
  bool same = m_looks->count() == int(looks.size());
  for(int i = 0; same && i < m_looks->count(); ++i)
    same = m_looks->itemText(i) == looks[size_t(i)].first && m_looks->itemData(i).toUInt() == looks[size_t(i)].second;
  if(!same) {
    m_looks->clear();
    for(const auto& [text, id] : looks)
      m_looks->addItem(text, id);
  }
  m_looks->setCurrentIndex(std::max(m_looks->findData(m_session.viewCamera()), 0));
  m_controls.refresh();
}

}  // namespace fv::app
