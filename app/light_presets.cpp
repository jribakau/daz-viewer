#include "app/light_presets.hpp"

#include "app/folders.hpp"
#include "engine/scene/sun_path.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string_view>
#include <vector>

namespace fv::app {

namespace {
using scene::Environment;
using scene::Season;
using scene::Sky;
using scene::Sun;
using scene::Surroundings;

// a portrait's key: brighter than the studio's own sun (2.2), as its fill is dimmed under it
constexpr float kPortraitKey = 3.0f;
// a softbox at arm's length, its width seen from the figure: a 60 cm box at 1.5 m is 23°
constexpr float kSoftboxDeg = 20.0f;
// split light's narrower box: a harder edge down the middle of the face
constexpr float kNarrowSoftboxDeg = 12.0f;
// the samples' HDRIs that the old app's presets light with (samples/hdri), and the photo studio's
// blur, at which its softboxes still read as softboxes
constexpr std::string_view kSamples         = "samples";
constexpr std::string_view kSampleImages    = "hdri";
constexpr std::string_view kPhotoStudio     = "brown_photostudio_02_2k.hdr";
constexpr std::string_view kOvercast        = "kloofendal_48d_partly_cloudy_puresky_2k.hdr";
constexpr float            kPhotoStudioBlur = 0.3f;
// the old app's groups of presets
const QString kOutdoor = QObject::tr("Outdoor");
const QString kStudio  = QObject::tr("Studio");
const QString kChecks  = QObject::tr("Checks");
// Two numbers are one setting within this, plus this share of the preset's (the old app's near): what a
// file's or the settings' saving leaves of a float, and far under any step of the Light tab's sliders
constexpr float kNearAbsolute = 1e-3f;
constexpr float kNearShare    = 1e-4f;
// Two sun azimuths are one within this, degrees, the turn taken round (the old app's)
constexpr float kSameAzimuthDeg = 0.05f;
constexpr float kFullTurnDeg    = 360.0f;
// How many folders below the samples their HDRIs are looked for in (the old app's discoverSamples)
constexpr int kSampleDepth = 3;
// an HDR image's extension, lower case
constexpr std::string_view kHdrExtension = ".hdr";
// a saved preset's keys in the settings' JSON
constexpr char kName[]            = "name";
constexpr char kEnvironment[]     = "environment";
constexpr char kSun[]             = "sun";
constexpr char kSource[]          = "source";
constexpr char kImage[]           = "image";
constexpr char kIntensity[]       = "intensity";
constexpr char kRotation[]        = "rotation";
constexpr char kPlainColor[]      = "plainColor";
constexpr char kBackground[]      = "background";
constexpr char kBlur[]            = "blur";
constexpr char kBackgroundColor[] = "backgroundColor";
constexpr char kOn[]              = "on";
constexpr char kAzimuth[]         = "azimuth";
constexpr char kElevation[]       = "elevation";
constexpr char kColor[]           = "color";
constexpr char kSoftness[]        = "softness";
constexpr char kSky[]             = "sky";
constexpr char kVisibility[]      = "visibility";
constexpr char kHour[]            = "hour";
constexpr char kSeason[]          = "season";
constexpr char kMoon[]            = "moon";
constexpr char kMoonPhase[]       = "moonPhase";
constexpr char kNight[]           = "night";
constexpr char kFollows[]         = "exposureFollowsSun";
constexpr char kCoverage[]        = "coverage";
constexpr char kThickness[]       = "thickness";
constexpr char kKind[]            = "kind";
constexpr char kMid[]             = "mid";
constexpr char kHigh[]            = "high";
constexpr char kSeed[]            = "seed";
constexpr char kDrift[]           = "drift";
constexpr char kDriftFrom[]       = "driftFrom";
// the physical sky's presets: the sun's place round the figure at each, degrees (the old app's), and the
// broken cloud's low cover
constexpr float kNoonAzimuth      = 30.0f;
constexpr float kMorningAzimuth   = 50.0f;
constexpr float kGoldenAzimuth    = 70.0f;
constexpr float kSunsetAzimuth    = 130.0f;
constexpr float kBlueAzimuth      = 160.0f;
constexpr float kAfternoonAzimuth = 40.0f;
constexpr float kBrokenCloud      = 0.5f;

QJsonArray colorJson(const glm::vec3& c) {
  return {double(c.x), double(c.y), double(c.z)};
}
glm::vec3 colorOf(const QJsonValue& value, glm::vec3 otherwise) {
  const QJsonArray c = value.toArray();
  return c.size() == 3 ? glm::vec3(float(c[0].toDouble()), float(c[1].toDouble()), float(c[2].toDouble())) : otherwise;
}
float numberOf(const QJsonObject& object, const char* key, float otherwise) {
  return object.contains(QLatin1String(key)) ? float(object[QLatin1String(key)].toDouble()) : otherwise;
}
// An enum's value the settings keep, within its values
template <class E>
E enumOf(const QJsonObject& object, const char* key, E last, E otherwise) {
  const int value = object[QLatin1String(key)].toInt(int(otherwise));
  return value >= 0 && value <= int(last) ? E(value) : otherwise;
}

// The sun as a key light: `intensity`, at `azimuthDeg` round the figure and `elevationDeg` up, a disk
// `diskDeg` across
Sun keyLight(float intensity, float azimuthDeg, float elevationDeg, float diskDeg, glm::vec3 color = Sun{}.color) {
  return Sun{
      .intensity    = intensity,
      .azimuthDeg   = azimuthDeg,
      .elevationDeg = elevationDeg,
      .color        = color,
      .softness     = diskDeg / Sun::kDiskDegreesPerSoftness,
  };
}

// The physical sky with the sun at the day's stop `stop` in summer, standing at `azimuthDeg` round the
// figure (the old app's sky())
LightPreset skyAt(const QString& label, const QString& tip, const char* stop, float azimuthDeg) {
  LightPreset preset{.label = label, .group = kOutdoor, .tip = tip};
  preset.environment.source     = Environment::Source::Sky;
  preset.environment.background = Environment::Background::Environment;
  preset.sun.azimuthDeg         = azimuthDeg;
  const double hour             = scene::stopHour(*scene::findStop(stop), Season::Summer);
  preset.sun.elevationDeg       = float(scene::sunAt(hour, Season::Summer).elevation);
  preset.sky.hour               = float(hour);
  preset.sky.season             = Season::Summer;
  return preset;
}

// The studio dimmed to a fill of `fill`, in front of a backdrop of `backdrop` (sRGB)
Environment studioFill(float fill, uint32_t backdrop) {
  return Environment{
      .intensity       = fill,
      .background      = Environment::Background::Color,
      .backgroundColor = scene::linearFromSrgb(backdrop),
  };
}

// A room of one colour, `walls`, in front of `backdrop` (both sRGB)
Environment room(uint32_t walls, uint32_t backdrop) {
  return Environment{
      .source          = Environment::Source::Plain,
      .plainColor      = scene::linearFromSrgb(walls),
      .background      = Environment::Background::Color,
      .backgroundColor = scene::linearFromSrgb(backdrop),
  };
}

// An HDRI's light alone, in `images`, shown behind as it is or `blur`red
Environment hdri(const std::filesystem::path& images, std::string_view name, float blur) {
  Environment environment{
      .source     = Environment::Source::Image,
      .background = blur > 0.0f ? Environment::Background::Blurred : Environment::Background::Environment,
      .image      = images / name,
  };
  if(blur > 0.0f)
    environment.blur = blur;
  return environment;
}
bool near(float now, float want) {
  return std::abs(now - want) <= kNearAbsolute + kNearShare * std::abs(want);
}

// One colour, as a colour picker shows it: 8-bit sRGB (the old app's hex strings)
bool sameColour(const glm::vec3& a, const glm::vec3& b) {
  return scene::srgbFromLinear(a) == scene::srgbFromLinear(b);
}

// `path` lower case with forward slashes, to compare as Windows does
std::string comparable(const std::filesystem::path& path) {
  std::string text = path.generic_string();
  std::ranges::transform(text, text.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  return text;
}

// Whether `have` is the image `want` names: a built-in's by its file's name, a saved one's by its path
bool sameImage(const std::filesystem::path& want, const std::filesystem::path& have, bool byName) {
  if(want.empty() || have.empty())
    return false;
  return byName ? comparable(want.filename()) == comparable(have.filename()) : comparable(want) == comparable(have);
}
}  // namespace

std::vector<LightPreset> lightPresets(const std::filesystem::path& images) {
  Sun none;
  none.on = false;
  // the old app's set-ups, as it had them, in its groups: the physical sky's first
  LightPreset cloudy = skyAt(QObject::tr("Broken cloud"),
                             QObject::tr("The physical sky on a summer afternoon with cumulus over half of it: the light dims and "
                                         "softens as a cloud crosses the sun"),
                             "afternoon", kAfternoonAzimuth);
  cloudy.sky.clouds.coverage = kBrokenCloud;
  LightPreset shade = skyAt(QObject::tr("Open shade"),
                            QObject::tr("The summer afternoon sky's light without the sun, as in a building's shadow: soft, "
                                        "cool and even"),
                            "afternoon", kAfternoonAzimuth);
  shade.sun.on                     = false;
  std::vector<LightPreset> presets = {
      skyAt(QObject::tr("Clear noon"),
            QObject::tr("The physical sky on a summer noon: the sun at its highest, hard short shadows from above"), "noon", kNoonAzimuth),
      skyAt(QObject::tr("Morning"), QObject::tr("The physical sky at 9 on a summer morning: clear light from the side and above"),
            "morning", kMorningAzimuth),
      skyAt(QObject::tr("Golden hour"),
            QObject::tr("The physical sky with the sun 6° up in the evening: warm, low light and long shadows"), "golden", kGoldenAzimuth),
      skyAt(QObject::tr("Sunset"), QObject::tr("The sun 1° up behind the figure's shoulder: a red rim against a glowing sky"),
            "sunset", kSunsetAzimuth),
      skyAt(QObject::tr("Blue hour"),
            QObject::tr("After sunset, the sun 4° under the horizon: cool sky light and no shadows"), "blue", kBlueAzimuth),
      cloudy,
      shade,
      {QObject::tr("Overcast"), kOutdoor, QObject::tr("Soft daylight from a cloudy sky, no sun: skin tone and diffuse colour"),
       hdri(images, kOvercast, 0.0f), none},
      {QObject::tr("Moonlight"), kOutdoor, QObject::tr("A stylised night: a dim, cold key from the moon and a dark blue fill"),
       room(0x141c2e, 0x05070c), keyLight(0.6f, -50.0f, 35.0f, 0.15f, scene::linearFromSrgb(0xa9bdff))},

      {QObject::tr("Studio"), kStudio, QObject::tr("The built-in studio and a softbox key from the front right: how the light starts"), {}, {}},
      {QObject::tr("Photo studio"), kStudio, QObject::tr("A real studio with softboxes, blurred behind: an everyday portrait"),
       hdri(images, kPhotoStudio, kPhotoStudioBlur), none},
      {QObject::tr("Rembrandt"), kStudio,
       QObject::tr("The key 45° to the side and 40° up, a dim fill: a lit triangle on the shadowed cheek"),
       studioFill(0.35f, 0x1b1d21), keyLight(kPortraitKey, -45.0f, 40.0f, kSoftboxDeg)},
      {QObject::tr("Loop"), kStudio, QObject::tr("The key 30° to the side and a little up: the nose's shadow loops down toward the cheek"),
       studioFill(0.5f, 0x202226), keyLight(kPortraitKey, -30.0f, 30.0f, kSoftboxDeg)},
      {QObject::tr("Split"), kStudio, QObject::tr("The key straight to the side: one half of the face lit, the other in shadow"),
       studioFill(0.15f, 0x121315), keyLight(kPortraitKey, -90.0f, 10.0f, kNarrowSoftboxDeg)},
      {QObject::tr("Butterfly"), kStudio, QObject::tr("The key high in front: a small shadow under the nose, the cheekbones drawn out"),
       studioFill(0.5f, 0x202226), keyLight(kPortraitKey, 0.0f, 50.0f, kSoftboxDeg)},

      {QObject::tr("Key light, dark"), kChecks,
       QObject::tr("One hard sun from the front left in a near-black room: highlights, coats and gloss maps"),
       room(0x101010, 0x0b0c0e), keyLight(4.0f, -40.0f, 25.0f, 0.225f)},
      {QObject::tr("Backlit"), kChecks, QObject::tr("The sun low behind the figure: light through ears, fingers and thin cloth"),
       room(0x1c1e22, 0x16181c), keyLight(5.0f, 180.0f, 12.0f, 0.3f)},
      {QObject::tr("White furnace"), kChecks,
       QObject::tr("Even white light from every side, no sun: a surface that neither gains nor loses energy fades into "
                   "the background"),
       room(0xffffff, 0xffffff), none},
  };
  // an HDRI's that isn't there isn't offered
  std::error_code unreadable;
  std::erase_if(presets, [&](const LightPreset& preset) {
    return !preset.environment.image.empty() && !std::filesystem::is_regular_file(preset.environment.image, unreadable);
  });
  for(LightPreset& preset : presets)
    preset.builtIn = true;
  return presets;
}

bool LightPreset::lights(const Surroundings& now) const {
  using Source                = Environment::Source;
  using Background            = Environment::Background;
  const Environment& want     = environment;
  const Environment& have     = now.environment;
  const bool         lit      = want.source == Source::Studio || want.source == Source::Image;  // what turns with it
  const bool         physical = want.source == Source::Sky;
  if(want.source != have.source || want.background != have.background || sun.on != now.sun.on)
    return false;
  if(want.source != Source::None && !near(have.intensity, want.intensity))
    return false;
  if(want.source == Source::Image && !sameImage(want.image, have.image, builtIn))
    return false;
  if(want.source == Source::Plain && !sameColour(want.plainColor, have.plainColor))
    return false;
  if(lit && !near(have.rotationDeg, want.rotationDeg))
    return false;
  if(want.background == Background::Color && !sameColour(want.backgroundColor, have.backgroundColor))
    return false;
  if(want.background == Background::Blurred && !near(have.blur, want.blur))
    return false;
  const bool samePlace = std::abs(std::remainder(now.sun.azimuthDeg - sun.azimuthDeg, kFullTurnDeg)) <= kSameAzimuthDeg
                         && near(now.sun.elevationDeg, sun.elevationDeg);
  if(physical) {
    // under the sky the sun's place sets its light, the sun on or off, and the clouds are the sky's: the low
    // tier's kind and depth where it has any, the arrangement where any tier has
    const scene::Clouds &a = now.sky.clouds, &b = this->sky.clouds;
    if(!samePlace || now.sky.season != this->sky.season || !near(now.sky.visibilityKm, this->sky.visibilityKm)
       || !near(a.coverage, b.coverage) || !near(a.mid, b.mid) || !near(a.high, b.high))
      return false;
    if(b.coverage > 0.0f && (!near(a.thicknessKm, b.thicknessKm) || a.kind != b.kind))
      return false;
    if(b.any() && a.seed != b.seed)
      return false;
    return !sun.on || near(now.sun.intensity, sun.intensity);  // its colour and size are the sky's
  }
  if(!sun.on)
    return true;  // its colour, size and place don't show
  return samePlace && near(now.sun.intensity, sun.intensity) && sameColour(now.sun.color, sun.color)
         && near(now.sun.softness, sun.softness);
}

Surroundings LightPreset::on(Surroundings surroundings) const {
  const std::filesystem::path loaded = surroundings.environment.image;
  surroundings.environment           = environment;
  surroundings.sun                   = sun;
  // the physical sky's own too; whether the exposure follows it is the camera's
  const bool follows                  = surroundings.sky.exposureFollowsSun;
  surroundings.sky                    = sky;
  surroundings.sky.exposureFollowsSun = follows;
  if(environment.image.empty())
    surroundings.environment.image = loaded;  // for the Image source to go back to
  return surroundings;
}

std::filesystem::path findSampleImages(const std::filesystem::path& from) {
  return findFolderAbove(from, std::filesystem::path(kSamples) / kSampleImages);
}

std::vector<std::filesystem::path> sampleImagesIn(const std::filesystem::path& samples) {
  std::vector<std::filesystem::path> found;
  std::error_code                    unreadable;  // a folder that can't be read is passed over
  if(samples.empty() || !std::filesystem::is_directory(samples, unreadable))
    return found;
  for(auto entry = std::filesystem::recursive_directory_iterator(samples, std::filesystem::directory_options::skip_permission_denied, unreadable);
      !unreadable && entry != std::filesystem::recursive_directory_iterator(); entry.increment(unreadable)) {
    if(entry->is_directory(unreadable) && entry.depth() >= kSampleDepth)
      entry.disable_recursion_pending();
    else if(entry->is_regular_file(unreadable) && comparable(entry->path().extension()) == kHdrExtension)
      found.push_back(entry->path());
  }
  std::ranges::sort(found);
  return found;
}

std::vector<SavedLightPreset> readSavedPresets(const QByteArray& kept) {
  std::vector<SavedLightPreset> out;
  for(const QJsonValue& entry : QJsonDocument::fromJson(kept).array()) {
    const QJsonObject preset = entry.toObject();
    const QString     name   = preset[QLatin1String(kName)].toString().trimmed();
    if(name.isEmpty())
      continue;
    const QJsonObject env = preset[QLatin1String(kEnvironment)].toObject();
    const QJsonObject sun = preset[QLatin1String(kSun)].toObject();
    SavedLightPreset  saved{.name = name};
    Environment&      e = saved.environment;
    const Environment was;
    e.source          = enumOf(env, kSource, Environment::Source::Sky, was.source);
    e.image           = std::filesystem::path(env[QLatin1String(kImage)].toString().toStdWString());
    e.intensity       = numberOf(env, kIntensity, was.intensity);
    e.rotationDeg     = numberOf(env, kRotation, was.rotationDeg);
    e.plainColor      = colorOf(env[QLatin1String(kPlainColor)], was.plainColor);
    e.background      = enumOf(env, kBackground, Environment::Background::Color, was.background);
    e.blur            = numberOf(env, kBlur, was.blur);
    e.backgroundColor = colorOf(env[QLatin1String(kBackgroundColor)], was.backgroundColor);
    Sun&      s       = saved.sun;
    const Sun before;
    s.on                  = sun[QLatin1String(kOn)].toBool(before.on);
    s.intensity           = numberOf(sun, kIntensity, before.intensity);
    s.azimuthDeg          = numberOf(sun, kAzimuth, before.azimuthDeg);
    s.elevationDeg        = numberOf(sun, kElevation, before.elevationDeg);
    s.color               = colorOf(sun[QLatin1String(kColor)], before.color);
    s.softness            = numberOf(sun, kSoftness, before.softness);
    const QJsonObject sky = preset[QLatin1String(kSky)].toObject();
    Sky&              k   = saved.sky;
    const Sky         wasSky;
    k.visibilityKm = numberOf(sky, kVisibility, wasSky.visibilityKm);
    if(sky[QLatin1String(kHour)].isDouble())
      k.hour = float(sky[QLatin1String(kHour)].toDouble());
    k.season              = enumOf(sky, kSeason, Season::Winter, wasSky.season);
    k.moon                = sky[QLatin1String(kMoon)].toBool(wasSky.moon);
    k.moonPhase           = numberOf(sky, kMoonPhase, wasSky.moonPhase);
    k.night               = sky[QLatin1String(kNight)].toBool(wasSky.night);
    k.exposureFollowsSun  = sky[QLatin1String(kFollows)].toBool(wasSky.exposureFollowsSun);
    k.clouds.coverage     = numberOf(sky, kCoverage, wasSky.clouds.coverage);
    k.clouds.thicknessKm  = numberOf(sky, kThickness, wasSky.clouds.thicknessKm);
    k.clouds.kind         = enumOf(sky, kKind, scene::Clouds::Kind::Stratus, wasSky.clouds.kind);
    k.clouds.mid          = numberOf(sky, kMid, wasSky.clouds.mid);
    k.clouds.high         = numberOf(sky, kHigh, wasSky.clouds.high);
    k.clouds.seed         = uint32_t(std::max(0, sky[QLatin1String(kSeed)].toInt(int(wasSky.clouds.seed))));
    k.clouds.driftKmh     = numberOf(sky, kDrift, wasSky.clouds.driftKmh);
    k.clouds.driftFromDeg = numberOf(sky, kDriftFrom, wasSky.clouds.driftFromDeg);
    out.push_back(std::move(saved));
  }
  return out;
}

QByteArray writeSavedPresets(const std::vector<SavedLightPreset>& presets) {
  QJsonArray all;
  for(const SavedLightPreset& preset : presets) {
    const Environment& e = preset.environment;
    const Sun&         s = preset.sun;
    QJsonObject        env{{kSource, int(e.source)},
                           {kImage, QString::fromStdWString(e.image.wstring())},
                           {kIntensity, double(e.intensity)},
                           {kRotation, double(e.rotationDeg)},
                           {kPlainColor, colorJson(e.plainColor)},
                           {kBackground, int(e.background)},
                           {kBlur, double(e.blur)},
                           {kBackgroundColor, colorJson(e.backgroundColor)}};
    QJsonObject        sun{{kOn, s.on},
                           {kIntensity, double(s.intensity)},
                           {kAzimuth, double(s.azimuthDeg)},
                           {kElevation, double(s.elevationDeg)},
                           {kColor, colorJson(s.color)},
                           {kSoftness, double(s.softness)}};
    const Sky&         k = preset.sky;
    QJsonObject        sky{{kVisibility, double(k.visibilityKm)},
                           {kSeason, int(k.season)},
                           {kMoon, k.moon},
                           {kMoonPhase, double(k.moonPhase)},
                           {kNight, k.night},
                           {kFollows, k.exposureFollowsSun},
                           {kCoverage, double(k.clouds.coverage)},
                           {kThickness, double(k.clouds.thicknessKm)},
                           {kKind, int(k.clouds.kind)},
                           {kMid, double(k.clouds.mid)},
                           {kHigh, double(k.clouds.high)},
                           {kSeed, int(k.clouds.seed)},
                           {kDrift, double(k.clouds.driftKmh)},
                           {kDriftFrom, double(k.clouds.driftFromDeg)}};
    if(k.hour)
      sky[QLatin1String(kHour)] = double(*k.hour);
    all.append(QJsonObject{{kName, preset.name}, {kEnvironment, env}, {kSun, sun}, {kSky, sky}});
  }
  return QJsonDocument(all).toJson(QJsonDocument::Compact);
}

std::vector<SavedLightPreset> withSaved(std::vector<SavedLightPreset> presets, SavedLightPreset saved) {
  const auto same = std::ranges::find_if(presets, [&](const SavedLightPreset& p) {
    return p.name.trimmed().compare(saved.name.trimmed(), Qt::CaseInsensitive) == 0;
  });
  if(same != presets.end())
    *same = std::move(saved);
  else
    presets.push_back(std::move(saved));
  return presets;
}

}  // namespace fv::app
