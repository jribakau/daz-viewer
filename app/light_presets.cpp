#include "app/light_presets.hpp"

#include <QObject>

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
  // the old app's set-ups, as it had them
  std::vector<LightPreset> presets = {
      {QObject::tr("Studio"), QObject::tr("The built-in studio and a softbox key from the front right: how the light starts"), {}, {}},
      {QObject::tr("Photo studio"), QObject::tr("A real studio with softboxes, blurred behind: an everyday portrait"),
       hdri(images, kPhotoStudio, kPhotoStudioBlur), none},
      {QObject::tr("Overcast"), QObject::tr("Soft daylight from a cloudy sky, no sun: skin tone and diffuse colour"),
       hdri(images, kOvercast, 0.0f), none},
      {QObject::tr("Rembrandt"), QObject::tr("The key 45° to the side and 40° up, a dim fill: a lit triangle on the shadowed cheek"),
       studioFill(0.35f, 0x1b1d21), keyLight(kPortraitKey, -45.0f, 40.0f, kSoftboxDeg)},
      {QObject::tr("Loop"), QObject::tr("The key 30° to the side and a little up: the nose's shadow loops down toward the cheek"),
       studioFill(0.5f, 0x202226), keyLight(kPortraitKey, -30.0f, 30.0f, kSoftboxDeg)},

      {QObject::tr("Split"), QObject::tr("The key straight to the side: one half of the face lit, the other in shadow"),
       studioFill(0.15f, 0x121315), keyLight(kPortraitKey, -90.0f, 10.0f, kNarrowSoftboxDeg)},
      {QObject::tr("Butterfly"), QObject::tr("The key high in front: a small shadow under the nose, the cheekbones drawn out"),
       studioFill(0.5f, 0x202226), keyLight(kPortraitKey, 0.0f, 50.0f, kSoftboxDeg)},
      {QObject::tr("Moonlight"), QObject::tr("A stylised night: a dim, cold key from the moon and a dark blue fill"),
       room(0x141c2e, 0x05070c), keyLight(0.6f, -50.0f, 35.0f, 0.15f, scene::linearFromSrgb(0xa9bdff))},

      {QObject::tr("Key light"), QObject::tr("One hard sun from the front left in a near-black room: highlights, coats and gloss maps"),
       room(0x101010, 0x0b0c0e), keyLight(4.0f, -40.0f, 25.0f, 0.225f)},
      {QObject::tr("Backlit"), QObject::tr("The sun low behind the figure: light through ears, fingers and thin cloth"),
       room(0x1c1e22, 0x16181c), keyLight(5.0f, 180.0f, 12.0f, 0.3f)},
      {QObject::tr("White furnace"),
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
  std::error_code unreadable;
  for(std::filesystem::path folder = from; !folder.empty(); folder = folder.parent_path()) {
    if(const std::filesystem::path images = folder / kSamples / kSampleImages; std::filesystem::is_directory(images, unreadable))
      return images;
    if(folder == folder.parent_path())
      break;  // the drive's root
  }
  return {};
}

}  // namespace fv::app
