#include "app/sky_controls.hpp"

#include "app/sun_dial.hpp"
#include "engine/scene/sun_dial.hpp"
#include "engine/scene/sun_path.hpp"

#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>

#include <cmath>

namespace fv::app {

namespace {
using scene::Clouds;
using scene::Season;
using scene::Sky;
using scene::Surroundings;

// the sliders' ranges, the old app's (LightingPanel)
const Range kAir{.min = Sky::kHaziestKm, .max = Sky::kClearestKm, .step = 0.1, .decimals = 1, .unit = QStringLiteral("km"), .logarithmic = true};
const Range kCover{.min = 0.0, .max = 100.0, .step = 1.0, .decimals = 0, .unit = QStringLiteral("%")};
const Range kThickness{.min = Clouds::kThinnestKm, .max = Clouds::kThickestKm, .step = 0.1, .decimals = 1, .unit = QStringLiteral("km")};
// the drift's slider, km/h: a breezy day's 20 to 40 well inside it, past it a time-lapse
const Range kDrift{.min = 0.0, .max = 200.0, .step = 1.0, .decimals = 0, .unit = QStringLiteral("km/h")};
const Range kDegreesAround{.min = -180.0, .max = 180.0, .step = 1.0, .decimals = 0, .unit = QStringLiteral("°")};
const Range kPhase{.min = 0.0, .max = 1.0, .step = 0.01, .decimals = 2};
// a cover's percent of a share
constexpr double kPercent = 100.0;
// the clock's slider: five minutes a step (the old app's 5/60 h), the day's 24 hours
constexpr int    kClockSteps   = 24 * 12;
constexpr double kStepsPerHour = 12.0;
// the stops' and the phases' buttons to a row
constexpr int kStopColumns  = 4;
constexpr int kPhaseColumns = 4;
// how often the dial looks where the view is from, ms, while it shows
constexpr int kViewPollMs = 250;
// a phase is a named one within this
constexpr double kAtPhase = 0.005;
// an hour is a stop's within a minute of it
constexpr double kAtStopHours = 1.0 / 60.0;
// the meter's hint: fewer stops than this aren't told; the bright sky behind holds the exposure back once
// it takes it under this share of the figure's (the old app's ExposurePanel)
constexpr double kLeastToldStops = 0.05;
constexpr double kHeldBackUnder  = 0.97;
// how often the meter's hint looks at the clouds' reading, ms, while it shows
constexpr int kReadingPollMs = 500;

// `stops` with its sign, to a tenth (the old app's `signed`: a minus sign, not a hyphen)
QString signedStops(double stops) {
  return QStringLiteral("%1%2").arg(stops >= 0.0 ? QStringLiteral("+") : QString(QChar(0x2212))).arg(std::abs(stops), 0, 'f', 1);
}

// The last row added to `form` shown while `shown`
void showWhile(Controls& controls, QFormLayout* form, std::function<bool()> shown) {
  const int row = form->rowCount() - 1;
  controls.onRefresh([form, row, shown = std::move(shown)] { form->setRowVisible(row, shown()); });
}
// A hint under the rows, wrapping, its text text()'s, shown while `shown`
void addHint(Controls& controls, QFormLayout* form, std::function<QString()> text, std::function<bool()> shown) {
  auto* hint = new QLabel;
  hint->setWordWrap(true);
  hint->setForegroundRole(QPalette::PlaceholderText);
  form->addRow(hint);
  const int row = form->rowCount() - 1;
  controls.onRefresh([form, row, hint, text = std::move(text), shown = std::move(shown)] {
    const bool visible = shown();
    form->setRowVisible(row, visible);
    if(visible)
      hint->setText(text());
  });
}
}  // namespace

QString skyMeterHint(const Surroundings& s, const scene::CloudReading& reading) {
  if(!underSky(s) || !s.sky.exposureFollowsSun)
    return {};
  const scene::SkyMeter meter      = scene::skyMeter(s);
  const double          meterStops = std::log2(meter.k);
  const double          cloudStops = -std::log2(scene::cloudLight(s, reading));
  QStringList           parts;
  if(meterStops > kLeastToldStops) {
    QString part =
        QObject::tr("%1 stops for the %2").arg(signedStops(meterStops), s.sun.on ? QObject::tr("sun's height") : QObject::tr("shade"));
    if(meter.k < meter.figure * kHeldBackUnder)
      part += QObject::tr(", %1 held back for the bright sky behind").arg(std::log2(meter.figure / meter.k), 0, 'f', 1);
    parts << part;
  }
  if(std::abs(cloudStops) >= kLeastToldStops)
    parts << (parts.isEmpty() ? QObject::tr("%1 stops for the clouds") : QObject::tr("%1 for the clouds")).arg(signedStops(cloudStops));
  return parts.isEmpty() ? QString() : parts.join(QStringLiteral("; ")) + QStringLiteral(".");
}

void addSkyMeterHint(Controls& controls, QFormLayout* form, SurroundingsNow now, std::function<scene::CloudReading()> reading) {
  auto* hint = new QLabel;
  hint->setWordWrap(true);
  hint->setForegroundRole(QPalette::PlaceholderText);
  form->addRow(hint);
  const int  row  = form->rowCount() - 1;
  const auto show = [form, row, hint, now, reading] {
    const QString text = skyMeterHint(now(), reading ? reading() : scene::CloudReading{});
    form->setRowVisible(row, !text.isEmpty());
    hint->setText(text);
  };
  controls.onRefresh(show);
  // the clouds are measured as the sky settles, after the edit: looked at again while the tab shows
  auto* poll = new QTimer(hint);
  poll->setInterval(kReadingPollMs);
  QObject::connect(poll, &QTimer::timeout, hint, [form, show] {
    if(form->parentWidget() && form->parentWidget()->isVisible())
      show();
  });
  poll->start();
}

bool underSky(const Surroundings& s) {
  return s.environment.source == scene::Environment::Source::Sky;
}

void addSkyRows(Controls& controls, QFormLayout* form, SurroundingsNow now, EditSurroundings edit) {
  const auto sky    = [now] { return underSky(now()); };
  const auto clouds = [now]() -> const Clouds& { return now().sky.clouds; };
  addHint(
      controls, form,
      [] { return QObject::tr("The sky's light follows the sun: set the time of day, or drag the sun, under Sun."); }, sky);
  controls.slider(
      form, QObject::tr("Air"),
      QObject::tr("How far you see through the sky's air: about 50 km on a clear day, 10 to 20 in a summer haze, under 5 a mist, 1 a fog. "
                  "Hazier air turns the sky milky and the horizon white, spreads the glow round the sun and dims it, and fades the far "
                  "land and clouds into the sky, all together"),
      kAir, [now] { return double(now().sky.visibilityKm > 0.0f ? now().sky.visibilityKm : Sky::kOwnVisibilityKm); },
      [edit](double km) {
        // back at the atmosphere's own: its own air, not a number near it
        edit([km](Surroundings& s) {
          s.sky.visibilityKm = std::abs(km - Sky::kOwnVisibilityKm) < 0.5 ? 0.0f : float(km);
        });
      });
  showWhile(controls, form, sky);
  controls.slider(
      form, QObject::tr("Low clouds"),
      QObject::tr("Clouds up to a kilometre or two, from a clear sky to overcast: the share of the ground they shade. A cloud over the "
                  "sun dims it and softens the shadows; the clouds take the sunset's colours"),
      kCover, [clouds] { return clouds().coverage * kPercent; },
      [edit](double v) { edit([v](Surroundings& s) { s.sky.clouds.coverage = float(v / kPercent); }); });
  showWhile(controls, form, sky);
  const auto low = [now, sky] { return sky() && now().sky.clouds.coverage > 0.0f; };
  controls.choice(
      form, QObject::tr("Type"),
      QObject::tr("Cumulus: heaped clouds with flat bases and billowing tops, fair weather. Stratocumulus: a low deck of lumps and rolls, "
                  "grey underneath, with blue between where it breaks. Stratus: a low, flat, grey sheet, overcast at full cover"),
      {QObject::tr("Cumulus"), QObject::tr("Stratocumulus"), QObject::tr("Stratus")},
      [clouds] { return int(clouds().kind); },
      [edit](int i) {
        // each kind comes at its own depth: a cumulus's 1.45 km would be a stratus ten times too deep
        edit([i](Surroundings& s) {
          s.sky.clouds.kind        = Clouds::Kind(i);
          s.sky.clouds.thicknessKm = Clouds::thicknessOf(Clouds::Kind(i));
        });
      });
  showWhile(controls, form, low);
  controls.slider(
      form, QObject::tr("Thickness"),
      QObject::tr("How deep the low clouds are, base to tops. Shallow cumulus stay white and let the sun through as a glow, deep ones "
                  "tower and go dark underneath; a deck goes greyer as it thickens"),
      kThickness, [clouds] { return double(clouds().thicknessKm); },
      [edit](double v) { edit([v](Surroundings& s) { s.sky.clouds.thicknessKm = float(v); }); });
  showWhile(controls, form, low);
  controls.slider(
      form, QObject::tr("Altocumulus"),
      QObject::tr("Mid clouds, 3 km up: fields of small rounded cloudlets with sky between, a mackerel sky. The share of the ground they "
                  "shade, over the low clouds and under the cirrus"),
      kCover, [clouds] { return clouds().mid * kPercent; },
      [edit](double v) { edit([v](Surroundings& s) { s.sky.clouds.mid = float(v / kPercent); }); });
  showWhile(controls, form, sky);
  controls.slider(
      form, QObject::tr("Cirrus"),
      QObject::tr("High clouds, 7.5 km up: white strands of ice. The share of the sky they veil; a veil the sun shines through, so they "
                  "shade less of the ground than the clouds below"),
      kCover, [clouds] { return clouds().high * kPercent; },
      [edit](double v) { edit([v](Surroundings& s) { s.sky.clouds.high = float(v / kPercent); }); });
  showWhile(controls, form, sky);
  const auto cloudy = [now, sky] { return sky() && now().sky.clouds.any(); };
  controls.action(
      form, QObject::tr("Arrangement"), QObject::tr("Other clouds over the same share of the sky"),
      [] { return QObject::tr("Shuffle"); }, [edit] { edit([](Surroundings& s) { ++s.sky.clouds.seed; }); });
  showWhile(controls, form, cloudy);
  controls.slider(
      form, QObject::tr("Drift"),
      QObject::tr("The wind at the clouds' height carries them over the land. 20-40 km/h is a breezy day; faster reads as a time-lapse"),
      kDrift, [clouds] { return double(clouds().driftKmh); },
      [edit](double v) { edit([v](Surroundings& s) { s.sky.clouds.driftKmh = float(v); }); });
  showWhile(controls, form, cloudy);
  const auto drifting = [now, cloudy] { return cloudy() && now().sky.clouds.driftKmh > 0.0f; };
  controls.slider(
      form, QObject::tr("Wind from"),
      QObject::tr("Where the wind blows the clouds from, as the sun's azimuth: at the sun's azimuth they come from behind the sun"),
      kDegreesAround, [clouds] { return double(clouds().driftFromDeg); },
      [edit](double v) { edit([v](Surroundings& s) { s.sky.clouds.driftFromDeg = float(v); }); });
  showWhile(controls, form, drifting);
  addHint(
      controls, form,
      [] {
        return QObject::tr(
            "While the clouds drift the view stays live and the still doesn't refine. Set Drift to 0 for a refined "
            "still: they stop where they are.");
      },
      drifting);
}

void addSunClockRows(Controls&                              controls,
                     QFormLayout*                           form,
                     SurroundingsNow                        now,
                     EditSurroundings                       edit,
                     std::function<std::optional<double>()> viewAzimuth) {
  const auto sky = [now] { return underSky(now()); };
  // the dial: the sun dragged on it, its day's arc and stops under the sky, the camera where the view is
  auto* dial = new SunDial(
      [edit, &controls](double azimuth, double elevation, bool began) {
        if(began)
          controls.newGesture();
        edit([azimuth, elevation](Surroundings& s) {
          s.sun.azimuthDeg   = float(azimuth);
          s.sun.elevationDeg = float(elevation);
        });
      },
      [edit, &controls](double hour) {
        controls.newGesture();
        edit([hour](Surroundings& s) { scene::putSunAt(s.sun, s.sky, hour, s.sky.season); });
      });
  auto* said = new QLabel;
  said->setAlignment(Qt::AlignCenter);
  said->setForegroundRole(QPalette::PlaceholderText);
  auto* box    = new QWidget;
  auto* column = new QVBoxLayout(box);
  column->setContentsMargins(0, 0, 0, 0);
  column->addWidget(dial);
  column->addWidget(said);
  form->addRow(box);
  const int  dialRow = form->rowCount() - 1;
  const auto show    = [now, sky, dial, said, viewAzimuth] {
    const Surroundings& s = now();
    SunDial::Shown      shown{
        .azimuth = s.sun.azimuthDeg, .elevation = s.sun.elevationDeg, .view = viewAzimuth(), .off = !s.sun.on};
    if(sky()) {
      shown.arc   = scene::dayArc(s.sun, s.sky);
      shown.stops = scene::dayStops(s.sun, s.sky);
    }
    dial->show(shown);
    said->setText(dial->said());
  };
  controls.onRefresh([form, dialRow, now, sky, show] {
    // off, the sun's place still sets the sky's light
    const bool visible = now().sun.on || sky();
    form->setRowVisible(dialRow, visible);
    if(visible)
      show();
  });
  // where the view looks from moves without the light: looked at while the dial shows
  auto* poll = new QTimer(dial);
  poll->setInterval(kViewPollMs);
  QObject::connect(poll, &QTimer::timeout, dial, [dial, show, viewAzimuth, seen = std::optional<double>()]() mutable {
    if(!dial->isVisible())
      return;
    if(const std::optional<double> view = viewAzimuth(); view != seen) {
      seen = view;
      show();
    }
  });
  poll->start();

  // the time of day: a slider of five-minute steps and the clock it reads, typed as one too
  auto* clockRow = new QWidget;
  auto* line     = new QHBoxLayout(clockRow);
  line->setContentsMargins(0, 0, 0, 0);
  auto* track = new QSlider(Qt::Horizontal);
  track->setRange(0, kClockSteps);
  auto* typed = new QLineEdit;
  typed->setMaximumWidth(typed->fontMetrics().horizontalAdvance(QStringLiteral("00:000")));
  line->addWidget(track, 1);
  line->addWidget(typed);
  form->addRow(QObject::tr("Time of day"), clockRow);
  const QString clockTip = QObject::tr(
      "Sun time, noon at the sun's highest, at 45° north: the sun's height and its place along its arc. Azimuth turns the arc round the "
      "figure");
  form->labelForField(clockRow)->setToolTip(clockTip);
  track->setToolTip(clockTip);
  const int  clockRowIndex = form->rowCount() - 1;
  const auto putAt         = [edit](double hour) {
    edit([hour](Surroundings& s) { scene::putSunAt(s.sun, s.sky, hour, s.sky.season); });
  };
  QObject::connect(track, &QSlider::sliderPressed, track, [&controls] { controls.newGesture(); });
  QObject::connect(track, &QSlider::valueChanged, track, [&controls, track, putAt](int place) {
    if(!track->isSliderDown())
      controls.stepped(track);
    putAt(place / kStepsPerHour);
  });
  QObject::connect(typed, &QLineEdit::editingFinished, typed, [&controls, typed, putAt] {
    if(const std::optional<double> hour = scene::parseClock(typed->text().toStdString())) {
      controls.newGesture();
      putAt(*hour);
    }
  });
  controls.onRefresh([form, clockRowIndex, track, typed, now, sky] {
    form->setRowVisible(clockRowIndex, sky());
    const std::optional<float> hour = now().sky.hour;
    const QSignalBlocker       quiet(track);
    track->setValue(int(std::lround(hour.value_or(float(scene::kNoon)) * kStepsPerHour)));
    if(!typed->hasFocus())
      typed->setText(hour ? QString::fromStdString(scene::clockText(*hour)) : QStringLiteral("—"));
  });

  // the day's stops, where the sun stands at each in the season
  QStringList stopLabels, stopTips;
  for(const scene::TimeStop& stop : scene::timeStops()) {
    stopLabels << QObject::tr(stop.label);
    stopTips << QObject::tr(stop.title);
  }
  controls.buttons(
      form, stopLabels, stopTips, kStopColumns,
      [now] {
        const Sky& s = now().sky;
        for(size_t i = 0; i < scene::timeStops().size(); ++i)
          if(s.hour && std::abs(scene::stopHour(scene::timeStops()[i], s.season) - *s.hour) < kAtStopHours)
            return int(i);
        return -1;
      },
      [edit](int i) {
        edit([i](Surroundings& s) {
          scene::putSunAt(s.sun, s.sky, scene::stopHour(scene::timeStops()[size_t(i)], s.sky.season), s.sky.season);
        });
      });
  showWhile(controls, form, sky);
  controls.choice(
      form, QObject::tr("Season"),
      QObject::tr("How high the sun's arc goes: noon at 68° in summer, 45° in spring and autumn, 22° in winter"),
      {QObject::tr("Summer"), QObject::tr("Spring / autumn"), QObject::tr("Winter")},
      [now] { return int(now().sky.season); },
      [edit](int i) {
        edit([i](Surroundings& s) {
          // on the arc: the hour kept, the sun moved to it in the new season; placed by hand, the season alone
          if(s.sky.hour)
            scene::putSunAt(s.sun, s.sky, *s.sky.hour, Season(i));
          else
            s.sky.season = Season(i);
        });
      });
  showWhile(controls, form, sky);
  addHint(
      controls, form,
      [now] {
        return now().sun.elevationDeg < 0.0f ?
                   QObject::tr("The sun is lower than it gets in this season: pick a time to put it on its arc.") :
                   QObject::tr("The sun is higher than it gets in this season: pick a time to put it on its arc.");
      },
      [now, sky] { return sky() && !now().sky.hour; });

  // the moon, where the clock and its phase put it, and the night's stars
  controls.toggle(
      form, QObject::tr("Moon"),
      QObject::tr("The moon, where the clock and its phase put it: drawn with its phase, and at night, once its light beats the "
                  "twilight's, the light of the scene"),
      [now] { return now().sky.moon; }, [edit](bool on) { edit([on](Surroundings& s) { s.sky.moon = on; }); });
  showWhile(controls, form, sky);
  const auto moonOn = [now, sky] { return sky() && now().sky.moon; };
  controls.slider(
      form, QObject::tr("Phase"),
      QObject::tr("How far round from the sun the moon stands: 0 new beside it, 0.5 full opposite it (rising at sunset), the quarters "
                  "between. A full moon gives about ten times a quarter's light"),
      kPhase, [now] { return double(now().sky.moonPhase); },
      [edit](double v) { edit([v](Surroundings& s) { s.sky.moonPhase = float(v); }); });
  showWhile(controls, form, moonOn);
  QStringList phaseLabels;
  for(const scene::NamedPhase& phase : scene::namedPhases())
    phaseLabels << QObject::tr(phase.label);
  controls.buttons(
      form, phaseLabels, QStringList(phaseLabels.size(), QString()), kPhaseColumns,
      [now] {
        for(size_t i = 0; i < scene::namedPhases().size(); ++i)
          if(std::abs(scene::namedPhases()[i].phase - now().sky.moonPhase) < kAtPhase)
            return int(i);
        return -1;
      },
      [edit](int i) { edit([i](Surroundings& s) { s.sky.moonPhase = float(scene::namedPhases()[size_t(i)].phase); }); });
  showWhile(controls, form, moonOn);
  addHint(
      controls, form,
      [now] {
        const std::optional<scene::MoonPlace> moon = scene::moonPlace(now());
        if(!moon)
          return QString();
        const QString phase = QObject::tr(scene::moonPhaseName(now().sky.moonPhase));
        if(moon->elevation <= 0.0)
          return QObject::tr("Moon (%1): under the horizon, %2° down").arg(phase).arg(std::lround(-moon->elevation));
        if(moon->light)
          return QObject::tr("Moon (%1): %2° up, lighting the scene").arg(phase).arg(std::lround(moon->elevation));
        return QObject::tr("Moon (%1): %2° up; the %3 outshines it")
            .arg(phase)
            .arg(std::lround(moon->elevation))
            .arg(now().sun.elevationDeg > 0.0f ? QObject::tr("sun") : QObject::tr("twilight"));
      },
      moonOn);
  controls.toggle(
      form, QObject::tr("Night sky"),
      QObject::tr("The stars where they stand at this hour (the Yale Bright Star Catalogue, to what the eye sees on a dark night), the "
                  "Milky Way, and the air's own faint glow, which lights a night without a moon"),
      [now] { return now().sky.night; }, [edit](bool on) { edit([on](Surroundings& s) { s.sky.night = on; }); });
  showWhile(controls, form, sky);
}

}  // namespace fv::app
