#include "app/stage_panels.hpp"

#include "app/light_presets.hpp"
#include "app/section.hpp"
#include "engine/session/session.hpp"

#include <QCoreApplication>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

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
const Range kSunIntensity{.min = 0.0, .max = 10.0, .step = 0.05};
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
// the light presets' buttons to a row, as wide as the panel's sliders keep it
constexpr int kPresetColumns = 3;
// where the last HDR image was chosen from, for the next (QSettings)
constexpr char kImageFolderKey[] = "light/imageFolder";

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
  // a setter of one part: the surroundings with `edit` made, drawn, and shown again
  const auto change = [this](auto edit) {
    return [this, edit](auto value) {
      Surroundings surroundings = m_session.document().stage.surroundings;
      edit(surroundings, value);
      m_session.setSurroundings(surroundings);
      m_controls.refresh();
    };
  };

  QFormLayout* presets = addSection(column, tr("Presets"), QStringLiteral("light.presets"));
  QStringList  labels, tips;
  for(const LightPreset& preset : m_presets) {
    labels << preset.label;
    tips << preset.tip;
  }
  m_controls.buttons(
      presets, labels, tips, kPresetColumns,
      [this, now] {
        const auto found = std::ranges::find_if(m_presets, [&](const LightPreset& p) { return p.lights(now()); });
        return found == m_presets.end() ? -1 : int(found - m_presets.begin());
      },
      [this](int i) {
        m_session.setSurroundings(m_presets[size_t(i)].on(m_session.document().stage.surroundings));
        m_controls.refresh();
      });

  using Source             = scene::Environment::Source;
  QFormLayout* environment = addSection(column, tr("Environment"), QStringLiteral("light.environment"));
  const auto   lit         = [now] {
    return now().environment.source == Source::Studio || now().environment.source == Source::Image;
  };
  m_controls.choice(
      environment, tr("Light"),
      tr("What lights the scene from all round: the studio, a room of soft light; one colour from every side; "
         "nothing, the sun alone; or an HDR image of a place."),
      {tr("Studio"), tr("Plain colour"), tr("None"), tr("HDR image")}, [now] { return int(now().environment.source); },
      [this, change](int i) {
        if(Source(i) == Source::Image && m_session.document().stage.surroundings.environment.image.empty())
          chooseImage();  // none loaded yet
        else
          change([](Surroundings& s, int source) { s.environment.source = Source(source); })(i);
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
  m_controls.color(
      environment, tr("Colour"), tr("The plain environment's colour"), [now] { return now().environment.plainColor; },
      change([](Surroundings& s, glm::vec3 c) { s.environment.plainColor = c; }),
      [now] { return now().environment.source == Source::Plain; });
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
  m_controls.toggle(sun, tr("Sunlight"), tr("The sun's direct light and its shadows. Off, the environment alone lights the scene."),
                    sunOn, change([](Surroundings& s, bool on) { s.sun.on = on; }));
  m_controls.slider(
      sun, tr("Azimuth"), tr("Round the figure: 0 in front of it, 90 on its left (the picture's right from the front)"),
      kDegreesAround, [now] { return double(now().sun.azimuthDeg); },
      change([](Surroundings& s, double v) { s.sun.azimuthDeg = float(v); }), sunOn);
  m_controls.slider(
      sun, tr("Elevation"), tr("Above the horizon"), kSunElevation, [now] { return double(now().sun.elevationDeg); },
      change([](Surroundings& s, double v) { s.sun.elevationDeg = float(v); }), sunOn);
  m_controls.slider(
      sun, tr("Intensity"), tr("The sun's light on a surface facing it"), kSunIntensity,
      [now] { return double(now().sun.intensity); }, change([](Surroundings& s, double v) { s.sun.intensity = float(v); }), sunOn);
  m_controls.color(
      sun, tr("Colour"), tr("The sun's colour"), [now] { return now().sun.color; },
      change([](Surroundings& s, glm::vec3 c) { s.sun.color = c; }), sunOn);
  m_controls.slider(
      sun, tr("Size"),
      tr("How wide the light is, seen from the figure, which sets how soft its shadows are: the real sun is 0.53°, a "
         "softbox at arm's length 20-30°"),
      kSunSize, [now] { return double(now().sun.softness * Sun::kDiskDegreesPerSoftness); },
      change([](Surroundings& s, double v) { s.sun.softness = float(v / Sun::kDiskDegreesPerSoftness); }), sunOn);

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
  const auto   groundOn = [now] { return now().ground.mode != Ground::Mode::Off; };
  m_controls.choice(
      ground, tr("Ground"), tr("A floor under the scene, at its lowest point, that its shadows fall on"),
      {tr("Floor"), tr("Off")}, [groundOn] { return groundOn() ? 0 : 1; },
      change([](Surroundings& s, int i) { s.ground.mode = i == 0 ? Ground::Mode::Floor : Ground::Mode::Off; }));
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

  addReset(column, this, tr("The light as it starts"), [this] {
    m_session.setSurroundings({});
    m_controls.refresh();
  });
  m_controls.refresh();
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

CameraPanel::CameraPanel(session::Session& session, QWidget* parent)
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

  QFormLayout* lens = addSection(column, tr("Lens"), QStringLiteral("camera.lens"));
  m_controls.slider(
      lens, tr("Focal length"),
      tr("As a 35 mm camera's: 24 a wide angle, 50 a normal lens, 85 a portrait lens. The camera stays where it "
         "stands."),
      kFocalLength, [this] { return double(m_session.document().stage.view.lens.focalLengthMm); },
      [this](double mm) {
        m_session.setLens({.focalLengthMm = float(mm)});
        m_controls.refresh();
      });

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
      image, tr("Saturation"), tr("0 is black and white, 1 as it is. Each colour keeps its brightness."), kSaturation,
      [look] { return double(look().saturation); }, setLook([](Look& l, double v) { l.saturation = float(v); }));
  m_controls.slider(
      image, tr("Vibrance"),
      tr("Saturates muted colours more than ones already strong, so skin doesn't go orange: + more colour, - less"),
      kVibrance, [look] { return double(look().vibrance); }, setLook([](Look& l, double v) { l.vibrance = float(v); }));
  m_controls.slider(
      image, tr("Vignette"), tr("How much the corners darken, as an old lens's do: of the frame, when there is one"),
      kVignette, [look] { return double(look().vignette); }, setLook([](Look& l, double v) { l.vignette = float(v); }));

  addReset(column, this, tr("The lens, the exposure and the image as they start"), [this] {
    m_session.setLook({});
    m_session.setLens({});
    m_controls.refresh();
  });
  m_controls.refresh();
}

}  // namespace fv::app
