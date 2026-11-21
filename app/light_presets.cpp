#include "app/light_presets.hpp"

#include <QObject>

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

// The old app's set-ups, as it had them; three to a row on the Light tab
std::vector<LightPreset> makePresets() {
  Sun none;
  none.on = false;
  return {
      {QObject::tr("Studio"), QObject::tr("The built-in studio and a softbox key from the front right: how the light starts"), {}, {}},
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
}
}  // namespace

Surroundings LightPreset::on(Surroundings surroundings) const {
  surroundings.environment = environment;
  surroundings.sun         = sun;
  return surroundings;
}

bool LightPreset::lights(const Surroundings& surroundings) const {
  return surroundings.environment == environment && surroundings.sun == sun;
}

std::span<const LightPreset> lightPresets() {
  static const std::vector<LightPreset> presets = makePresets();
  return presets;
}

}  // namespace fv::app
