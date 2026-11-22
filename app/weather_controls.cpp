#include "app/weather_controls.hpp"

#include "app/section.hpp"

#include <QFormLayout>
#include <QLabel>
#include <QVBoxLayout>

#include <array>
#include <cmath>

namespace fv::app {

namespace {
using scene::Ground;
using scene::Haze;
using scene::Rain;
using scene::Surroundings;

// the sliders' ranges, the old app's (LightingPanel)
const Range kUnit{.min = 0.0, .max = 1.0, .step = 0.01};
// how far one sees through the haze: a smoky room's to a city's evening air, on a log track
const Range kHazeVisibility{.min         = Haze::kNearestM,
                            .max         = Haze::kFarthestM,
                            .step        = 1.0,
                            .decimals    = 0,
                            .unit        = QStringLiteral("m"),
                            .logarithmic = true};
const Range kHazeGlow{.min = 0.0, .max = Haze::kMostGlow, .step = 0.01};
// how high it reaches: a stage's low fog to a valley's mist, on a log track
const Range kHazeHeight{.min = Haze::kLowestM, .max = Haze::kHighestM, .step = 0.1, .decimals = 1, .unit = QStringLiteral("m"), .logarithmic = true};
/// The height the haze thins over once it is made to (Even off): a room's, the track's middle
constexpr float kHazeFirstHeightM = 2.0f;
// how hard it rains: a drizzle's least to a cloudburst's, on a log track
const Range kRainRate{.min         = Rain::kLightestMmH,
                      .max         = Rain::kHardestMmH,
                      .step        = 0.1,
                      .decimals    = 1,
                      .unit        = QStringLiteral("mm/h"),
                      .logarithmic = true};
const Range kRainWind{.min = 0.0, .max = Rain::kWindiestMs, .step = 0.5, .decimals = 1, .unit = QStringLiteral("m/s")};
// the water's depth in centimetres: a puddle's to a pool's (the old app's 5 to 300)
constexpr double kCentimetres = 100.0;
const Range      kDepth{.min = 5.0, .max = 300.0, .step = 1.0, .decimals = 0, .unit = QStringLiteral("cm")};
// the floor's Ripples show once it holds puddles (the old app's)
constexpr float kRipplesFrom = Ground::kPuddlesFrom;
// the rates as the weather reports them (the old app's RAIN_STOPS), mm/h, and a stop is the rate within this
struct RainStop {
  const char* label;
  float       rate;
};
constexpr std::array<RainStop, 5> kRainStops   = {{{QT_TRANSLATE_NOOP("Weather", "Drizzle"), 1.0f},
                                                   {QT_TRANSLATE_NOOP("Weather", "Light"), 2.5f},
                                                   {QT_TRANSLATE_NOOP("Weather", "Moderate"), 5.0f},
                                                   {QT_TRANSLATE_NOOP("Weather", "Heavy"), 10.0f},
                                                   {QT_TRANSLATE_NOOP("Weather", "Downpour"), 50.0f}}};
constexpr float                   kAtStop      = 1e-4f;
constexpr int                     kStopColumns = 3;
// the ground's modes as the choice lists them, in Ground::Mode's order
constexpr std::array<Ground::Mode, 4> kModes = {Ground::Mode::Floor, Ground::Mode::Water, Ground::Mode::Catcher, Ground::Mode::Off};

// The last row added to `form` shown while `shown`
void showWhile(Controls& controls, QFormLayout* form, std::function<bool()> shown) {
  const int row = form->rowCount() - 1;
  controls.onRefresh([form, row, shown = std::move(shown)] { form->setRowVisible(row, shown()); });
}
}  // namespace

bool floorShown(const Surroundings& s) {
  return s.ground.mode == Ground::Mode::Floor || s.ground.mode == Ground::Mode::Water;
}

void addGroundRows(Controls& controls, QFormLayout* form, SurroundingsNow now, EditSurroundings edit) {
  controls.choice(
      form, QObject::tr("Ground"),
      QObject::tr("What is under the figures. Floor: a grey floor (20%, as average ground) that fades out round them and bounces light "
                  "up. Water: the floor under clear water, as deep as Depth, out to the horizon: the figures stand in it, and the "
                  "waves move what is seen through it. Shadows only: only the shadows on the background, as a photo composite has "
                  "them. None: nothing under the figures"),
      {QObject::tr("Floor"), QObject::tr("Water"), QObject::tr("Shadows only"), QObject::tr("None")},
      [now] { return int(std::ranges::find(kModes, now().ground.mode) - kModes.begin()); },
      [edit](int i) { edit([i](Surroundings& s) { s.ground.mode = kModes[size_t(i)]; }); });
  const auto floor = [now] { return now().ground.mode == Ground::Mode::Floor; };
  const auto water = [now] { return now().ground.mode == Ground::Mode::Water; };
  controls.slider(
      form, QObject::tr("Wet"),
      QObject::tr("Water on the floor: damp patches at first, all of it damp by the middle, puddles from a third of the way that join "
                  "until the floor is under a sheet of water. Wet ground is darker and glossier; the puddles reflect. For water the "
                  "figures stand in, Ground's Water"),
      kUnit, [now] { return double(now().ground.wet); },
      [edit](double v) { edit([v](Surroundings& s) { s.ground.wet = float(v); }); });
  showWhile(controls, form, floor);
  controls.slider(
      form, QObject::tr("Depth"),
      QObject::tr("How deep the water stands over the floor. Clear water takes the red first: the deeper, the bluer the floor and what "
                  "stands in it"),
      kDepth, [now] { return double(now().ground.depthM) * kCentimetres; },
      [edit](double v) { edit([v](Surroundings& s) { s.ground.depthM = float(v / kCentimetres); }); });
  showWhile(controls, form, water);
  controls.slider(
      form, QObject::tr("Waves"), QObject::tr("A gentle swell, a few centimetres from trough to crest at most: 0 is still water"),
      kUnit, [now] { return double(now().ground.waves); },
      [edit](double v) { edit([v](Surroundings& s) { s.ground.waves = float(v); }); });
  showWhile(controls, form, water);
  controls.slider(
      form, QObject::tr("Ripples"), QObject::tr("A breeze on the water: 0 is still, a mirror"), kUnit,
      [now] { return double(now().ground.ripples); },
      [edit](double v) { edit([v](Surroundings& s) { s.ground.ripples = float(v); }); });
  showWhile(controls, form, [now, floor, water] { return water() || (floor() && now().ground.wet > kRipplesFrom); });
}

void addWeatherSections(Controls& controls, QVBoxLayout* column, SurroundingsNow now, EditSurroundings edit) {
  auto* hazeSection = new Section(QObject::tr("Haze"), QStringLiteral("light.haze"));
  column->addWidget(hazeSection);
  QFormLayout* haze = hazeSection->form();
  controls.toggle(
      haze, QObject::tr("Haze in the air"),
      QObject::tr("A thin haze lit by every light in the scene, whatever the environment: beams from spotlights, halos round lamps and "
                  "signs, a far wall veiled. It is between the eye and what it sees: what a mirror or a window shows isn't hazed again, "
                  "and light on its way to a surface isn't dimmed by it. A preset leaves it as it is"),
      [now] { return now().haze.on; }, [edit](bool on) { edit([on](Surroundings& s) { s.haze.on = on; }); });
  const auto hazy = [now] { return now().haze.on; };
  controls.slider(
      haze, QObject::tr("Visibility"),
      QObject::tr("How far you see through it: at this distance a dark object keeps 2% of its contrast. Around 20 m is a smoky club, "
                  "100 m beams in a room with its far wall veiled, a few hundred metres a city's evening haze"),
      kHazeVisibility, [now] { return double(now().haze.visibilityM); },
      [edit](double v) { edit([v](Surroundings& s) { s.haze.visibilityM = float(v); }); });
  showWhile(controls, haze, hazy);
  controls.slider(
      haze, QObject::tr("Glow"),
      QObject::tr("How much the haze sends light on rather than aside: the halo round a light you look toward, and how faint a beam is "
                  "seen from its side. 0 scatters every way alike"),
      kHazeGlow, [now] { return double(now().haze.glow); },
      [edit](double v) { edit([v](Surroundings& s) { s.haze.glow = float(v); }); });
  showWhile(controls, haze, hazy);
  controls.toggle(
      haze, QObject::tr("Even"), QObject::tr("Even through the height; off, thickest at the floor and thinning above it (Height)"),
      [now] { return now().haze.heightM <= 0.0f; },
      [edit](bool even) { edit([even](Surroundings& s) { s.haze.heightM = even ? 0.0f : kHazeFirstHeightM; }); });
  showWhile(controls, haze, hazy);
  controls.slider(
      haze, QObject::tr("Height"),
      QObject::tr("How high it reaches: thickest at the floor, thinning to a third over this height above it, so beams and halos are "
                  "strongest low down. Visibility is then the floor's"),
      kHazeHeight, [now] { return double(now().haze.heightM > 0.0f ? now().haze.heightM : kHazeFirstHeightM); },
      [edit](double v) { edit([v](Surroundings& s) { s.haze.heightM = float(v); }); });
  showWhile(controls, haze, [now] { return now().haze.on && now().haze.heightM > 0.0f; });
  controls.slider(
      haze, QObject::tr("Patches"),
      QObject::tr("How uneven it is: soft clumps of thicker and thinner haze, from none to twice the density, so a beam shows the air "
                  "it crosses. They stay where they are"),
      kUnit, [now] { return double(now().haze.patches); },
      [edit](double v) { edit([v](Surroundings& s) { s.haze.patches = float(v); }); });
  showWhile(controls, haze, hazy);

  auto* rainSection = new Section(QObject::tr("Rain"), QStringLiteral("light.rain"));
  column->addWidget(rainSection);
  QFormLayout* rain = rainSection->form();
  controls.toggle(
      rain, QObject::tr("Rain in the air"),
      QObject::tr("Drops falling round the camera, as many and as big as the rate gives and as fast as their size, each drawn as the "
                  "streak its fall makes while the shutter is open. They show the world round them and glow with the sun behind "
                  "them, and none falls under a roof or a tree. What they reach gets wet: darker and glossier, flat ground and roofs "
                  "puddled, the harder it rains; under a roof stays dry. A preset leaves it as it is"),
      [now] { return now().rain.on; }, [edit](bool on) { edit([on](Surroundings& s) { s.rain.on = on; }); });
  const auto raining = [now] { return now().rain.on; };
  controls.slider(
      rain, QObject::tr("Rate"),
      QObject::tr("How hard it rains, millimetres an hour: about 1 a drizzle, 2.5 light rain, 7.5 heavy, 50 a downpour. Harder rain has "
                  "more drops and bigger ones, and leaves more puddles: none in a drizzle, all the flat ground can hold from 10"),
      kRainRate, [now] { return double(now().rain.rateMmH); },
      [edit](double v) { edit([v](Surroundings& s) { s.rain.rateMmH = float(v); }); });
  showWhile(controls, rain, raining);
  QStringList labels, tips;
  for(const RainStop& stop : kRainStops) {
    labels << QObject::tr(stop.label);
    tips << QObject::tr("%1 mm an hour").arg(double(stop.rate));
  }
  controls.buttons(
      rain, labels, tips, kStopColumns,
      [now] {
        for(size_t i = 0; i < kRainStops.size(); ++i)
          if(std::abs(now().rain.rateMmH - kRainStops[i].rate) < kAtStop)
            return int(i);
        return -1;
      },
      [edit, &controls](int i) {
        controls.newGesture();  // a step of its own, not the last drag's
        edit([i](Surroundings& s) { s.rain.rateMmH = kRainStops[size_t(i)].rate; });
      });
  showWhile(controls, rain, raining);
  controls.slider(
      rain, QObject::tr("Wind"),
      QObject::tr("The wind at the ground, metres a second, which slants the drops: it blows from where the clouds' wind does (the "
                  "physical sky's Wind from)"),
      kRainWind, [now] { return double(now().rain.windMs); },
      [edit](double v) { edit([v](Surroundings& s) { s.rain.windMs = float(v); }); });
  showWhile(controls, rain, raining);
  controls.toggle(
      rain, QObject::tr("Falling"), QObject::tr("The drops fall in the view; off, they hold where they are, as in a photograph"),
      [now] { return now().rain.falling; }, [edit](bool on) { edit([on](Surroundings& s) { s.rain.falling = on; }); });
  showWhile(controls, rain, raining);
}

}  // namespace fv::app
