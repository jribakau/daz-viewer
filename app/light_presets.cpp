#include "app/light_presets.hpp"

#include "app/folders.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>

#include <algorithm>
#include <string_view>
#include <vector>

namespace fv::app {

namespace {
using scene::Environment;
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
}  // namespace

std::vector<LightPreset> lightPresets(const std::filesystem::path& images) {
  Sun none;
  none.on = false;
  // the old app's set-ups, as it had them, in its groups (its physical sky's need a sky the renderer
  // hasn't yet: Clear noon, Morning, Golden hour, Sunset, Blue hour, Broken cloud and Open shade)
  std::vector<LightPreset> presets = {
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
  return presets;
}

Surroundings LightPreset::on(Surroundings surroundings) const {
  const std::filesystem::path loaded = surroundings.environment.image;
  surroundings.environment           = environment;
  surroundings.sun                   = sun;
  if(environment.image.empty())
    surroundings.environment.image = loaded;  // for the Image source to go back to
  return surroundings;
}

std::filesystem::path findSampleImages(const std::filesystem::path& from) {
  return findFolderAbove(from, std::filesystem::path(kSamples) / kSampleImages);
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
    e.source          = enumOf(env, kSource, Environment::Source::Image, was.source);
    e.image           = std::filesystem::path(env[QLatin1String(kImage)].toString().toStdWString());
    e.intensity       = numberOf(env, kIntensity, was.intensity);
    e.rotationDeg     = numberOf(env, kRotation, was.rotationDeg);
    e.plainColor      = colorOf(env[QLatin1String(kPlainColor)], was.plainColor);
    e.background      = enumOf(env, kBackground, Environment::Background::Color, was.background);
    e.blur            = numberOf(env, kBlur, was.blur);
    e.backgroundColor = colorOf(env[QLatin1String(kBackgroundColor)], was.backgroundColor);
    Sun&      s       = saved.sun;
    const Sun before;
    s.on           = sun[QLatin1String(kOn)].toBool(before.on);
    s.intensity    = numberOf(sun, kIntensity, before.intensity);
    s.azimuthDeg   = numberOf(sun, kAzimuth, before.azimuthDeg);
    s.elevationDeg = numberOf(sun, kElevation, before.elevationDeg);
    s.color        = colorOf(sun[QLatin1String(kColor)], before.color);
    s.softness     = numberOf(sun, kSoftness, before.softness);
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
    all.append(QJsonObject{{kName, preset.name}, {kEnvironment, env}, {kSun, sun}});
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
