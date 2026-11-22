#include "engine/io/scene_file.hpp"

#include "engine/core/mapped_file.hpp"
#include "engine/io/pose_names.hpp"
#include "engine/scene/color.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <unordered_map>

namespace fv::io {

// kept in the order the file has its keys, so a file written over keeps it (and its diff stays small)
using Json = nlohmann::ordered_json;

struct SceneJson {
  Json json;
};

namespace {

using scene::Environment;
using scene::Ground;
using scene::Sun;
using scene::Surroundings;

// The newest scene file version this reader knows (sceneFile.ts's SCENE_VERSION); a newer one is
// read as far as it goes, with a note
constexpr int kSceneVersion = 3;
// the most Subdivision the app's Render tab offers, and so a scene file saves; more isn't one of its
constexpr int kMostSubdivision = 2;
// A free view's up this close to +Y (the distance between unit vectors) is upright, as is a camera's
// right this close to level: a saved float's noise isn't a lean, and a lean this small wouldn't show
constexpr float kUprightTolerance = 1e-4f;
// How far ahead of a camera prop that doesn't say the point it orbits is, metres: a figure across a
// room (the app's fixed focus)
constexpr float kDefaultCameraTarget = 3.0f;
// The widest a spot's cone may be, radians from its axis: a quarter turn (glTF's bound)
constexpr float kWidestCone = 1.57079633f;
// "#rrggbb": the hash, then two hex digits a channel
constexpr size_t kHexColorLength = 7;
constexpr int    kHexBase        = 16;
constexpr int    kHexDigits      = 6;
// A file's rotation angles (`e`) are its quaternion's when the two turns' quaternions are this close
// (1 - |dot|): within a sixth of a degree, past a saved float's rounding and too little to see
constexpr float kSameRotation = 1e-6f;
// what a material edit's alphaMode names, as the renderer has it ("hash" is a stochastic cut, which
// is how the renderer draws a blend's strands)
constexpr std::pair<std::string_view, scene::Material::Alpha> kAlphaModes[] = {{"opaque", scene::Material::Alpha::Opaque},
                                                                               {"cutout", scene::Material::Alpha::Mask},
                                                                               {"hash", scene::Material::Alpha::Blend},
                                                                               {"blend", scene::Material::Alpha::Blend}};
// the strongest normal map an edit makes: the Material panel's slider's end
constexpr float kMostNormalStrength = 2.0f;
// No bound on a number, and an elevation's bound in degrees
constexpr float kAnyNumber  = std::numeric_limits<float>::max();
constexpr float kRightAngle = 90.0f;
// the most contrast and saturation the old renderer took (fv_lighting.cpp's grade): twice as it is
constexpr float kMostGrade = 2.0f;
// a colour temperature in mireds is this over its kelvin (micro reciprocal degrees); the app's warmth's
// reach either way (fv_lighting.cpp): a strong warming filter is 50
constexpr float kMiredScale = 1e6f;
constexpr float kMostWarmth = 300.0f;
// a percent-escape's hex digits (sceneFile.ts writes a name as encodeURIComponent has it)
constexpr size_t kEscapeDigits = 2;
// The light mix's groups (lightMix.ts's MIX_GROUPS): the app reads no others, and a tint of white
// leaves a group's colour as it is
constexpr std::string_view kMixGroups[] = {"sky", "sun", "glow", "lamps", "lamps2", "lamps3"};
constexpr uint32_t         kWhite       = 0xffffff;

const Json* member(const Json& object, std::string_view key) {
  if(!object.is_object())
    return nullptr;
  const auto found = object.find(key);
  return found == object.end() ? nullptr : &*found;
}

std::optional<float> numberOf(const Json* value) {
  if(!value || !value->is_number())
    return std::nullopt;
  // read wide: a double past a float's range has no float to become
  const double number = value->get<double>();
  if(!std::isfinite(number) || std::abs(number) > double(std::numeric_limits<float>::max()))
    return std::nullopt;
  return float(number);
}

std::optional<glm::vec3> vec3Of(const Json* value) {
  if(!value || !value->is_array() || value->size() != 3)
    return std::nullopt;
  glm::vec3 v;
  for(glm::length_t i = 0; i < 3; ++i) {
    const auto component = numberOf(&(*value)[size_t(i)]);
    if(!component)
      return std::nullopt;
    v[i] = *component;
  }
  return v;
}

std::string stringOf(const Json* value) {
  return value && value->is_string() ? value->get<std::string>() : std::string();
}

bool isTrue(const Json* value) {
  return value && value->is_boolean() && value->get<bool>();
}

// "#rrggbb" in either case, as 0xrrggbb; none for anything else (lightMix.ts's completeMix)
std::optional<uint32_t> hexColorOf(const Json* value) {
  const std::string hex = stringOf(value);
  if(hex.size() != kHexColorLength || hex[0] != '#')
    return std::nullopt;
  uint32_t rgb            = 0;
  const auto [end, error] = std::from_chars(hex.data() + 1, hex.data() + hex.size(), rgb, kHexBase);
  if(error != std::errc() || end != hex.data() + hex.size())
    return std::nullopt;
  return rgb;
}

// Changes the `part` of the lighting's `field` to `value`
template <class Part, class T>
void change(Changes<Surroundings>& changes, Part Surroundings::* part, T Part::* field, T value) {
  changes.add([part, field, value](Surroundings& surroundings) { (surroundings.*part).*field = value; });
}

// A number the file gives in [min, max] changes the field; anything else leaves it
template <class Part>
void readNumber(Changes<Surroundings>& changes,
                const Json&            object,
                std::string_view       key,
                Part Surroundings::* part,
                float Part::* field,
                float         min,
                float         max) {
  if(const auto number = numberOf(member(object, key)); number && *number >= min && *number <= max)
    change(changes, part, field, *number);
}

template <class Part>
void readColor(Changes<Surroundings>& changes, const Json& object, std::string_view key, Part Surroundings::* part, glm::vec3 Part::* field) {
  if(const auto rgb = hexColorOf(member(object, key)))
    change(changes, part, field, scene::linearFromSrgb(*rgb));
}

// The lens's depth of field (the app's CameraLens): a number in range changes it, anything else
// leaves it
void readLens(const Json& lens, scene::Lens& to) {
  using Lens = scene::Lens;
  if(const Json* on = member(lens, "dof"); on && on->is_boolean())
    to.depthOfField = on->get<bool>();
  if(const auto fStop = numberOf(member(lens, "fStop")); fStop && *fStop > 0.0f)
    to.fStop = *fStop;
  if(const std::string mode = stringOf(member(lens, "focusMode")); mode == "target" || mode == "manual")
    to.focus = mode == "target" ? Lens::Focus::Target : Lens::Focus::Distance;
  if(const auto distance = numberOf(member(lens, "focusDistance")); distance && *distance >= Lens::kNearestFocusM)
    to.focusDistanceM = *distance;
  if(const auto blades = numberOf(member(lens, "blades")); blades && *blades >= 0.0f && *blades <= float(Lens::kMostBlades))
    to.blades = int(*blades);
  if(const auto rotation = numberOf(member(lens, "bladeRotation")))
    to.bladeRotationDeg = *rotation;
}

void readView(const Json& file, SceneFile& out) {
  const Json* view = member(file, "view");
  if(!view)
    return;
  const Json* free = member(*view, "free");
  if(!free)
    return;
  const auto eye    = vec3Of(member(*free, "position"));
  const auto target = vec3Of(member(*free, "target"));
  if(!eye || !target) {
    out.notes.push_back("the free view's position or target isn't three numbers: it isn't used");
    return;
  }
  scene::CameraView camera{.eye = *eye, .target = *target};
  // negated, so an up of no length (whose normal is NaN) is noted too
  if(const auto up = vec3Of(member(*free, "up")); up && !(glm::distance(glm::normalize(*up), glm::vec3(0, 1, 0)) <= kUprightTolerance))
    out.notes.push_back("the free view leans (its up isn't +Y): the camera is kept upright");
  if(const Json* lens = member(*free, "lens")) {
    if(const auto focalLength = numberOf(member(*lens, "focalLength")); focalLength && *focalLength > 0.0f)
      camera.lens.focalLengthMm = *focalLength;
    readLens(*lens, camera.lens);
  }
  out.view = camera;
}

void readLook(const Json& file, SceneFile& out) {
  const Json* raster = member(file, "raster");
  if(!raster)
    return;
  using ToneMap = scene::Look::ToneMap;
  if(const std::string name = stringOf(member(*raster, "toneMap")); !name.empty()) {
    const ToneMap toneMap = name == "aces" ? ToneMap::Aces : ToneMap::Neutral;
    if(toneMap == ToneMap::Neutral && name != "neutral")
      out.notes.push_back(std::format("the {} tone map isn't drawn yet: Neutral stands in", name));
    out.look.add([toneMap](scene::Look& look) { look.toneMap = toneMap; });
  }
  if(stringOf(member(*raster, "exposureMode")) == "physical")
    out.notes.push_back("physical exposure (shutter, ISO) isn't read yet: the simple exposure stands in");
  if(const auto exposure = numberOf(member(*raster, "exposure")); exposure && *exposure > 0.0f)
    out.look.add([exposure = *exposure](scene::Look& look) { look.exposure = exposure; });

  // the grade: a number in its range changes it; anything else leaves it
  using Look           = scene::Look;
  const auto readGrade = [&](const Json& object, std::string_view key, float Look::* field, float min, float max) {
    if(const auto number = numberOf(member(object, key)); number && *number >= min && *number <= max)
      out.look.add([field, value = *number](Look& look) { look.*field = value; });
  };
  readGrade(*raster, "whiteBalance", &Look::whiteBalanceK, Look::kMinWhiteBalanceK, Look::kMaxWhiteBalanceK);
  readGrade(*raster, "tint", &Look::tint, -Look::kMaxTint, Look::kMaxTint);
  readGrade(*raster, "contrast", &Look::contrast, 0.0f, kMostGrade);
  readGrade(*raster, "saturation", &Look::saturation, 0.0f, kMostGrade);
  readGrade(*raster, "vignette", &Look::vignette, -1.0f, 1.0f);
  // bloom and local exposure (lift shadows, hold highlights), as the app's Image section had them
  readGrade(*raster, "bloom", &Look::bloom, 0.0f, Look::kMostBloom);
  readGrade(*raster, "star", &Look::bloomStar, 0.0f, 1.0f);
  readGrade(*raster, "localShadows", &Look::liftShadows, 0.0f, 1.0f);
  readGrade(*raster, "localHighlights", &Look::holdHighlights, 0.0f, 1.0f);
  if(const Json* grade = member(*raster, "grade")) {
    readGrade(*grade, "vibrance", &Look::vibrance, -1.0f, 1.0f);
    // warmth, the app's shift of the white balance on top of it in mireds, is in the white balance here
    if(const auto warmth = numberOf(member(*grade, "warmth")); warmth && *warmth != 0.0f && std::abs(*warmth) <= kMostWarmth)
      out.look.add([warmth = *warmth](Look& look) {
        const float mireds = std::clamp(kMiredScale / look.whiteBalanceK - warmth,
                                        kMiredScale / Look::kMaxWhiteBalanceK, kMiredScale / Look::kMinWhiteBalanceK);
        look.whiteBalanceK = kMiredScale / mireds;
      });
  }
}

void readEnvironment(const Json& lighting, const std::filesystem::path& folder, SceneFile& out) {
  using Source = Environment::Source;
  if(const std::string from = stringOf(member(lighting, "envSource")); from == "hdr") {
    const std::string           named = stringOf(member(lighting, "hdri"));
    const std::filesystem::path found = named.empty() ? std::filesystem::path() : findMoved(named, folder);
    if(found.empty()) {
      out.notes.push_back(named.empty() ? std::string("its HDR environment names no file: the studio stands in") :
                                          std::format("its HDRI {} isn't found: the studio stands in", named));
      change(out.surroundings, &Surroundings::environment, &Environment::source, Source::Studio);
    } else {
      change(out.surroundings, &Surroundings::environment, &Environment::image, found);
      change(out.surroundings, &Surroundings::environment, &Environment::source, Source::Image);
    }
  } else if(!from.empty()) {
    const Source source = from == "plain" ? Source::Plain : from == "none" ? Source::None : Source::Studio;
    if(source == Source::Studio && from != "studio")
      out.notes.push_back(std::format("the {} environment isn't drawn yet: the studio stands in", from));
    change(out.surroundings, &Surroundings::environment, &Environment::source, source);
  }
  readNumber(out.surroundings, lighting, "envIntensity", &Surroundings::environment, &Environment::intensity, 0.0f, kAnyNumber);
  readNumber(out.surroundings, lighting, "envRotation", &Surroundings::environment, &Environment::rotationDeg, -kAnyNumber, kAnyNumber);
  readColor(out.surroundings, lighting, "plainColor", &Surroundings::environment, &Environment::plainColor);

  using Background = Environment::Background;
  if(const std::string background = stringOf(member(lighting, "background")); !background.empty()) {
    if(background == "environment")
      change(out.surroundings, &Surroundings::environment, &Environment::background, Background::Environment);
    else if(background == "blurred")
      change(out.surroundings, &Surroundings::environment, &Environment::background, Background::Blurred);
    else if(background == "color")
      change(out.surroundings, &Surroundings::environment, &Environment::background, Background::Color);
    else
      out.notes.push_back(std::format("its background \"{}\" isn't one this app knows: the background is left as it was", background));
  }
  readNumber(out.surroundings, lighting, "backgroundBlur", &Surroundings::environment, &Environment::blur, 0.0f, 1.0f);
  readColor(out.surroundings, lighting, "backgroundColor", &Surroundings::environment, &Environment::backgroundColor);
}

void readSun(const Json& lighting, SceneFile& out) {
  if(const Json* on = member(lighting, "sunEnabled"); on && on->is_boolean())
    change(out.surroundings, &Surroundings::sun, &Sun::on, on->get<bool>());
  readNumber(out.surroundings, lighting, "sunIntensity", &Surroundings::sun, &Sun::intensity, 0.0f, kAnyNumber);
  readNumber(out.surroundings, lighting, "sunAzimuth", &Surroundings::sun, &Sun::azimuthDeg, -kAnyNumber, kAnyNumber);
  readNumber(out.surroundings, lighting, "sunElevation", &Surroundings::sun, &Sun::elevationDeg, -kRightAngle, kRightAngle);
  readColor(out.surroundings, lighting, "sunColor", &Surroundings::sun, &Sun::color);
  readNumber(out.surroundings, lighting, "sunShadowSoftness", &Surroundings::sun, &Sun::softness, 0.0f, Sun::kMaxSoftness);
}

// The light mix scales the sky, the sun, the glow and the lamps by stops and tints: it does nothing
// with every group on, at 0 stops, white. What the app wouldn't take (another group, a tint that
// isn't "#rrggbb") it leaves as nothing too.
bool mixDoesNothing(const Json& lighting) {
  const Json* mix = member(lighting, "mix");
  if(!mix)
    return true;
  for(const std::string_view group : kMixGroups) {
    const Json* level = member(*mix, group);
    if(!level)
      continue;
    if(const Json* on = member(*level, "on"); on && on->is_boolean() && !on->get<bool>())
      return false;
    if(numberOf(member(*level, "stops")).value_or(0.0f) != 0.0f)
      return false;
    if(hexColorOf(member(*level, "tint")).value_or(kWhite) != kWhite)
      return false;
  }
  return true;
}

// What the renderer doesn't draw yet of what the file lights the scene with
void noteLightNotDrawn(const Json& lighting, const Json* raster, SceneFile& out) {
  if(!mixDoesNothing(lighting))
    out.notes.push_back("the light mix (stops and tints by group) isn't applied yet");
  if(isTrue(member(lighting, "hazeEnabled")))
    out.notes.push_back("its haze isn't drawn yet");
  if(isTrue(member(lighting, "rainEnabled")))
    out.notes.push_back("its rain isn't drawn yet");
  if(raster && numberOf(member(*raster, "groundWater")).value_or(0.0f) > 0.0f)
    out.notes.push_back("the water on its ground isn't drawn yet");
}

void readSurroundings(const Json& file, const std::filesystem::path& folder, SceneFile& out) {
  const Json* raster = member(file, "raster");
  if(const Json* lighting = member(file, "lighting"); lighting && lighting->is_object()) {
    readEnvironment(*lighting, folder, out);
    readSun(*lighting, out);
    noteLightNotDrawn(*lighting, raster, out);
  }

  if(raster) {
    // the floor as the Light tab leaves it (this app's: the old app's floor was its own)
    readColor(out.surroundings, *raster, "groundColor", &Surroundings::ground, &Ground::color);
    readNumber(out.surroundings, *raster, "groundRoughness", &Surroundings::ground, &Ground::roughness, 0.0f, 1.0f);
    readNumber(out.surroundings, *raster, "groundFade", &Surroundings::ground, &Ground::fade, 0.0f, kAnyNumber);
  }
  using Mode             = Ground::Mode;
  const std::string mode = raster ? stringOf(member(*raster, "ground")) : std::string();
  if(mode.empty())
    return;
  if(mode == "floor")
    change(out.surroundings, &Surroundings::ground, &Ground::mode, Mode::Floor);
  else if(mode == "off")
    change(out.surroundings, &Surroundings::ground, &Ground::mode, Mode::Off);
  else if(mode == "water" || mode == "catcher") {
    change(out.surroundings, &Surroundings::ground, &Ground::mode, mode == "water" ? Mode::Water : Mode::Catcher);
    out.notes.push_back(std::format("the ground's {} isn't drawn yet: a floor stands in", mode));
  } else
    out.notes.push_back(std::format("its ground \"{}\" isn't one this app knows: the ground is left as it was", mode));
}

// `text` with its percent-escapes ("%21") decoded; a broken one is kept as it is
std::string unescaped(const std::string& text) {
  std::string out;
  for(size_t i = 0; i < text.size(); ++i) {
    unsigned value = 0;
    if(text[i] == '%' && i + kEscapeDigits < text.size()) {
      const char* digits = text.data() + i + 1;
      if(const auto [end, error] = std::from_chars(digits, digits + kEscapeDigits, value, kHexBase);
         error == std::errc() && end == digits + kEscapeDigits) {
        out += char(value);
        i += kEscapeDigits;
        continue;
      }
    }
    out += text[i];
  }
  return out;
}

// A prop's transform in its parent: translation, rotation (a quaternion, x y z w) and scale, each as
// it was when the file gives none; its rotation's angles (`e`) as the file gives them where they are
// that rotation, else worked out from it
scene::Transform transformOf(const Json* transform) {
  scene::Transform out;
  if(!transform)
    return out;
  out.translation = vec3Of(member(*transform, "t")).value_or(glm::vec3(0.0f));
  out.scale       = vec3Of(member(*transform, "s")).value_or(glm::vec3(1.0f));
  glm::quat r(1.0f, 0.0f, 0.0f, 0.0f);
  if(const Json* q = member(*transform, "r"); q && q->is_array() && q->size() == 4) {
    const auto x = numberOf(&(*q)[0]), y = numberOf(&(*q)[1]), z = numberOf(&(*q)[2]), w = numberOf(&(*q)[3]);
    if(x && y && z && w && glm::length(glm::vec4(*x, *y, *z, *w)) > 0.0f)
      r = glm::normalize(glm::quat(*w, *x, *y, *z));
  }
  out.setRotation(r);
  if(const auto e = vec3Of(member(*transform, "e")); e && std::abs(glm::dot(glm::quat(glm::radians(*e)), r)) >= 1.0f - kSameRotation)
    out.eulerDeg = *e;
  return out;
}

using Kind = SceneProp::Kind;
Kind kindOf(const std::string& name) {
  if(name == "model")
    return Kind::Model;
  // the app's DAZ kinds (a "figure" before version 3 named each of them)
  if(name == "figure" || name == "character" || name == "creature" || name == "set" || name == "vehicle" || name == "prop")
    return Kind::Daz;
  if(name == "camera")
    return Kind::Camera;
  if(name == "light")
    return Kind::Light;
  return Kind::Group;
}

// The file's props, each with where it comes from, then placed through its parents
// A material's edits (its record's `edits`); null values are edits taken off, which aren't saved
MaterialEdits readEdits(const Json& record) {
  MaterialEdits out;
  const Json*   edits = member(record, "edits");
  if(!edits || !edits->is_object())
    return out;
  const auto unit = [](const Json& value) -> std::optional<float> {
    const auto number = numberOf(&value);
    return number && *number >= 0.0f && *number <= 1.0f ? number : std::nullopt;
  };
  for(const auto& [key, value] : edits->items()) {
    if(value.is_null())
      continue;
    bool read = true;
    if(key == "color") {
      const auto rgb = hexColorOf(&value);
      read           = rgb.has_value();
      if(rgb)
        out.color = scene::linearFromSrgb(*rgb);
    } else if(key == "roughness")
      read = (out.roughness = unit(value)).has_value();
    else if(key == "metalness")
      read = (out.metallic = unit(value)).has_value();
    else if(key == "opacity")
      read = (out.opacity = unit(value)).has_value();
    else if(key == "specular")
      read = (out.specular = unit(value)).has_value();
    else if(key == "normalStrength") {
      const auto number = numberOf(&value);
      read              = number && *number >= 0.0f && *number <= kMostNormalStrength;
      if(read)
        out.normalStrength = number;
    } else if(key == "alphaMode") {
      const std::string mode  = stringOf(&value);
      const auto        found = std::ranges::find(kAlphaModes, mode, [](const auto& m) { return m.first; });
      read                    = found != std::end(kAlphaModes);
      if(read)
        out.alpha = found->second;
    } else
      read = false;
    if(!read)
      out.unmade.push_back(key);
  }
  return out;
}

// A pose value's kinds and axes as the file names them (the old app's pose::kindName and axis names)
constexpr const auto& kPoseKinds = kPoseKindNames;
constexpr const auto& kPoseAxes  = kPoseAxisNames;
static_assert(std::size(kPoseAxes) == size_t(SceneProp::kGeneralScaleAxis) + 1);
static_assert(std::size(kPoseKinds) == size_t(SceneProp::PoseValue::Kind::Scale) + 1);

// An entry of a figure's pose ({bone, kind, axis, value}); none for one of a kind or an axis that isn't
// known
std::optional<SceneProp::PoseValue> poseValueOf(const Json& entry) {
  using Motion              = SceneProp::PoseValue::Kind;
  const std::string    kind = stringOf(member(entry, "kind")), axis = stringOf(member(entry, "axis"));
  const auto           value  = numberOf(member(entry, "value"));
  const auto           kindAt = std::ranges::find(kPoseKinds, kind);
  const auto           axisAt = std::ranges::find(kPoseAxes, axis);
  SceneProp::PoseValue read{.bone = stringOf(member(entry, "bone"))};
  if(read.bone.empty() || kindAt == std::end(kPoseKinds) || axisAt == std::end(kPoseAxes) || !value)
    return std::nullopt;
  read.kind  = Motion(kindAt - std::begin(kPoseKinds));
  read.axis  = int(axisAt - std::begin(kPoseAxes));
  read.value = *value;
  if(read.axis == SceneProp::kGeneralScaleAxis && read.kind != Motion::Scale)
    return std::nullopt;  // a general axis is a scale's
  return read;
}

// A figure's pose ([{bone, kind, axis, value}]): a value of a kind or an axis that isn't known is
// counted in a note
void readPose(const Json* pose, SceneProp& prop, std::vector<std::string>& notes) {
  if(!pose || !pose->is_array())
    return;
  size_t unknown = 0;
  for(const Json& entry : *pose)
    if(auto read = poseValueOf(entry))
      prop.pose.push_back(std::move(*read));
    else
      ++unknown;
  if(unknown > 0)
    notes.push_back(std::format("{} of {}'s pose values aren't a bone's rotation, translation or scale", unknown, prop.name));
}

// A light prop's light (the app's PropLight): what it doesn't give stays as scene::Light has it. One
// that gives none is left out; its linking to the props it lights or shadows is noted.
std::optional<scene::Light> readLight(const Json* record, const std::string& name, std::vector<std::string>& notes) {
  if(!record || !record->is_object()) {
    notes.push_back(std::format("its light {} says nothing of its light: it is left out", name));
    return std::nullopt;
  }
  using Type = scene::Light::Type;
  scene::Light      light;
  const std::string type = stringOf(member(*record, "type"));
  light.type             = type == "spot" ? Type::Spot : type == "directional" ? Type::Directional : Type::Point;
  if(type != "point" && type != "spot" && type != "directional")
    notes.push_back(std::format("its light {} is of a kind this app doesn't know ({}): a point light stands in", name, type));
  if(const auto rgb = hexColorOf(member(*record, "color")))
    light.color = scene::linearFromSrgb(*rgb);
  if(const auto intensity = numberOf(member(*record, "intensity")); intensity && *intensity >= 0.0f)
    light.intensity = *intensity;
  const float radius = std::max(numberOf(member(*record, "radius")).value_or(0.0f), 0.0f);
  light.size         = light.type == Type::Directional ? scene::Light::directionalSize(radius) : radius;
  if(const auto outer = numberOf(member(*record, "outer")); outer && *outer >= 0.0f)
    light.outerCone = std::min(*outer, kWidestCone);
  if(const auto inner = numberOf(member(*record, "inner")); inner && *inner >= 0.0f)
    light.innerCone = std::min(*inner, light.outerCone);
  // light linking (protocol 77): "only" with any list, or "except" with props in it, lights or
  // shadows less than everything
  const auto linked = [&](std::string_view mode, std::string_view props) {
    const std::string how  = stringOf(member(*record, mode));
    const Json*       list = member(*record, props);
    return how == "only" || (how == "except" && list && list->is_array() && !list->empty());
  };
  if(linked("litMode", "litProps") || linked("shadowMode", "shadowProps"))
    notes.push_back(std::format("its light {}'s linking (what it lights, what casts its shadows) isn't applied: it lights everything",
                                name));
  return light;
}

// A camera prop's lens and target (the app's PropCamera): what it doesn't give stays as scene::Lens
// has it
SceneProp::Camera readCamera(const Json* record, const std::string& name, std::vector<std::string>& notes) {
  SceneProp::Camera camera{.targetDistance = kDefaultCameraTarget};
  if(!record || !record->is_object())
    return camera;
  if(const auto focalLength = numberOf(member(*record, "focalLength")); focalLength && *focalLength > 0.0f)
    camera.lens.focalLengthMm = *focalLength;
  readLens(*record, camera.lens);
  if(const auto target = numberOf(member(*record, "targetDistance")); target && *target > 0.0f)
    camera.targetDistance = *target;
  if(const auto flash = numberOf(member(*record, "flash")); flash && *flash > 0.0f)
    notes.push_back(std::format("its camera {}'s flash isn't drawn yet", name));
  return camera;
}

// The view through the camera prop the file's view looks through (`view.active`), in place of its
// free view: where the camera stands, looking down its -Z at the point its target distance ahead,
// through its lens. One that leans is kept upright.
void readActiveCamera(const Json& file, SceneFile& out) {
  const Json* view   = member(file, "view");
  const Json* active = view ? member(*view, "active") : nullptr;
  if(!active || active->is_null())
    return;
  const std::string id    = stringOf(active);
  const auto        found = std::ranges::find(out.props, id, &SceneProp::id);
  const glm::vec3   ahead = found != out.props.end() ? -glm::vec3(found->toWorld[2]) : glm::vec3(0.0f);
  if(found == out.props.end() || !found->camera || !(glm::length(ahead) > 0.0f)) {
    out.notes.push_back(std::format("the view looks through {}, which isn't a camera it has: {}", active->dump(),
                                    out.view ? "the free view stands in" : "the view stays as it was"));
    return;
  }
  const glm::vec3 eye(found->toWorld[3]);
  const glm::vec3 forward = glm::normalize(ahead);
  out.view =
      scene::CameraView{.eye = eye, .target = eye + forward * found->camera->targetDistance, .lens = found->camera->lens};
  // its right, across its view, should be level
  if(const glm::vec3 right = glm::cross(forward, glm::vec3(found->toWorld[1]));
     glm::length(right) > 0.0f && std::abs(glm::normalize(right).y) > kUprightTolerance)
    out.notes.push_back(std::format("the camera {} it looks through leans: it is kept upright", found->name));
}

// A prop's material edits, by key (each material's are its own: their order doesn't matter)
MaterialEditList readMaterials(const Json* materials) {
  MaterialEditList out;
  if(materials && materials->is_object())
    for(const auto& [key, record] : materials->items())
      if(MaterialEdits edits = readEdits(record); edits != MaterialEdits{})
        out.emplace_back(key, std::move(edits));
  return out;
}

void readProps(const Json& file, const std::filesystem::path& folder, SceneFile& out) {
  const Json* props = member(file, "props");
  if(!props || !props->is_array())
    return;
  std::vector<glm::mat4> toParent;
  std::vector<bool>      visible;
  for(const Json& record : *props) {
    if(!record.is_object())
      continue;
    SceneProp prop{.id = stringOf(member(record, "id")), .parent = stringOf(member(record, "parent"))};
    prop.kindName = stringOf(member(record, "kind"));
    prop.kind     = kindOf(prop.kindName);
    prop.name     = unescaped(stringOf(member(record, "name")));
    if(prop.kind == Kind::Group && prop.kindName != "group")
      out.notes.push_back(std::format("its prop {} is a {}, which isn't known: it is kept as a group", prop.name, prop.kindName));
    if(const Json* source = member(record, "source")) {
      const std::string path = stringOf(member(*source, "path")), rel = stringOf(member(*source, "rel"));
      if(prop.kind == Kind::Daz)
        prop.asset = rel.empty() ? path : rel;
      else if(prop.kind == Kind::Model) {
        for(const std::string& named : {path, rel})
          if(prop.file.empty() && !named.empty())
            prop.file = findMoved(named, folder);
        if(prop.file.empty())
          out.notes.push_back(std::format("its model {} isn't found at {}", prop.name, path.empty() ? rel : path));
      }
    }
    // what a figure wears: its items shown, each by its path in the library, with its colour; then
    // the presets over it, as the app put them back on (fv_host_scene.cpp's restore)
    if(const Json* figure = member(record, "figure"); figure && prop.kind == Kind::Daz) {
      if(const Json* worn = member(*figure, "worn"); worn && worn->is_array())
        for(const Json& item : *worn) {
          const Json* shown = member(item, "visible");
          if(const std::string rel = stringOf(member(item, "rel"));
             !rel.empty() && (!shown || !shown->is_boolean() || shown->get<bool>()))
            prop.worn.push_back({.asset = rel, .color = stringOf(member(item, "color"))});
        }
      for(const char* key : {"materialPresets", "skin", "eyes", "makeup", "materialPresetsOver"}) {
        const Json* presets = member(*figure, key);
        if(presets && presets->is_array()) {
          for(const Json& preset : *presets)
            if(std::string rel = stringOf(&preset); !rel.empty())
              prop.presets.push_back(std::move(rel));
        } else if(std::string rel = stringOf(presets); !rel.empty())
          prop.presets.push_back(std::move(rel));
      }
      prop.materials = readMaterials(member(*figure, "materials"));
      readPose(member(*figure, "pose"), prop, out.notes);
      if(const Json* morphs = member(*figure, "morphs"); morphs && morphs->is_object())
        for(const auto& [name, value] : morphs->items())
          if(const auto number = numberOf(&value))
            prop.morphs.emplace_back(name, *number);
      const Json* dforce = member(*figure, "dforce");
      prop.dforce        = dforce && dforce->is_boolean() && dforce->get<bool>();
    }
    if(const Json* model = member(record, "model"); model && prop.kind == Kind::Model)
      prop.materials = readMaterials(member(*model, "materials"));
    if(prop.kind == Kind::Light)
      prop.light = readLight(member(record, "light"), prop.name, out.notes);
    if(prop.kind == Kind::Camera)
      prop.camera = readCamera(member(record, "camera"), prop.name, out.notes);
    prop.transform = transformOf(member(record, "transform"));
    toParent.push_back(prop.transform.matrix());
    const Json* shown = member(record, "visible");
    prop.visible      = !shown || !shown->is_boolean() || shown->get<bool>();
    visible.push_back(prop.visible);
    out.props.push_back(std::move(prop));
  }

  // each through its parents, up to one that isn't listed; a loop of parents is cut where it closes
  std::unordered_map<std::string, size_t> byId;
  for(size_t i = 0; i < out.props.size(); ++i)
    byId.emplace(out.props[i].id, i);
  for(size_t i = 0; i < out.props.size(); ++i) {
    SceneProp& prop    = out.props[i];
    prop.toWorld       = toParent[i];
    prop.shown         = visible[i];
    std::string parent = prop.parent;
    for(size_t depth = 0; !parent.empty() && depth < out.props.size(); ++depth) {
      const auto found = byId.find(parent);
      if(found == byId.end())
        break;
      prop.toWorld = toParent[found->second] * prop.toWorld;
      prop.shown   = prop.shown && visible[found->second];
      parent       = out.props[found->second].parent;
    }
  }
}

void noteTheRest(const Json& file, SceneFile& out) {
  // a backdrop of no kind, or "none", is nothing to draw
  if(const Json* backdrop = member(file, "backdrop")) {
    if(const std::string kind = stringOf(member(*backdrop, "kind")); !kind.empty() && kind != "none")
      out.notes.push_back(std::format("its backdrop ({}) isn't drawn yet", kind));
  }
}

// ---- Writing: each part beside where it is read, under the same keys

// Whole numbers a JSON number holds exactly, as a double does (JavaScript's safe integers): 2^53
constexpr double kExactWhole = 9007199254740992.0;
// Room for a float's shortest decimal ("-1.17549435e-38")
constexpr size_t kFloatChars = 32;
// The file's indent, as the app's JSON.stringify(scene, null, 2) wrote it
constexpr int kIndent = 2;
// Beside the file, while it is written: then it takes the file's place
constexpr char kSavingSuffix[] = ".saving";

// `value` as the shortest decimal that reads back as it (0.65, not 0.6499999761581421), a whole one as
// a whole number, as the app's JSON.stringify wrote them; null for one that isn't a number
Json numberJson(float value) {
  if(!std::isfinite(value))
    return nullptr;
  char       text[kFloatChars];
  const auto written  = std::to_chars(text, text + kFloatChars, value);
  double     shortest = 0.0;
  std::from_chars(text, written.ptr, shortest);
  if(shortest == std::trunc(shortest) && std::abs(shortest) < kExactWhole)
    return int64_t(shortest);
  return shortest;
}
Json vec3Json(const glm::vec3& v) {
  return Json::array({numberJson(v.x), numberJson(v.y), numberJson(v.z)});
}
// A linear colour as "#rrggbb", sRGB (hexColorOf's)
Json hexJson(const glm::vec3& linear) {
  return std::format("#{:0{}x}", scene::srgbFromLinear(linear), kHexDigits);
}
// A path as the app wrote one: whole, UTF-8, with forward slashes
Json pathJson(const std::filesystem::path& path) {
  const std::u8string text = path.generic_u8string();
  return std::string(text.begin(), text.end());
}
// `name` as unescaped() reads it back
std::string escaped(const std::string& name) {
  std::string out;
  for(const char c : name)
    out += c == '%' ? std::string("%25") : std::string(1, c);
  return out;
}

// `object`'s `key`, made an object if it is anything else
Json& objectIn(Json& object, const char* key) {
  if(!object.is_object())
    object = Json::object();
  Json& at = object[key];
  if(!at.is_object())
    at = Json::object();
  return at;
}

// What changed of a part of the stage (`now`) since `was`, written to the file's `section` (its
// `lighting`, its `raster`), which is made once something goes in it: each value that isn't as it was,
// every one without a `was`
template <class T>
struct Changed {
  const T&    now;
  const T*    was;
  Json&       file;
  const char* section;

  template <class F>
  bool of(F T::* field) const {
    return !was || !(now.*field == was->*field);
  }
  void put(const char* key, Json value) const { objectIn(file, section)[key] = std::move(value); }
  void number(float T::* field, const char* key) const {
    if(of(field))
      put(key, numberJson(now.*field));
  }
  void flag(bool T::* field, const char* key) const {
    if(of(field))
      put(key, now.*field);
  }
  void color(glm::vec3 T::* field, const char* key) const {
    if(of(field))
      put(key, hexJson(now.*field));
  }
  /// `name` gives the file's name of the field's value
  template <class F, class Name>
  void named(F T::* field, const char* key, Name name) const {
    if(of(field))
      put(key, name(now.*field));
  }
};

// The look into the file's `raster` (readLook's): a field the look gains is a line here
void writeLook(const scene::Look& look, const scene::Look* was, Json& file) {
  using Look = scene::Look;
  const Changed<Look> changed{look, was, file, "raster"};
  changed.named(&Look::toneMap, "toneMap",
                [](Look::ToneMap map) { return map == Look::ToneMap::Aces ? "aces" : "neutral"; });
  if(changed.of(&Look::exposure)) {
    changed.put("exposure", numberJson(look.exposure));
    changed.put("exposureMode", "simple");  // the exposure this app has
  }
  if(changed.of(&Look::whiteBalanceK)) {
    changed.put("whiteBalance", numberJson(look.whiteBalanceK));
    // the app's warmth, a shift on top of it, is in the white balance here: none is left over it
    if(const Json* grade = member(objectIn(file, "raster"), "grade"); grade && member(*grade, "warmth"))
      objectIn(objectIn(file, "raster"), "grade")["warmth"] = 0;
  }
  changed.number(&Look::tint, "tint");
  changed.number(&Look::contrast, "contrast");
  changed.number(&Look::saturation, "saturation");
  changed.number(&Look::vignette, "vignette");
  changed.number(&Look::bloom, "bloom");
  changed.number(&Look::bloomStar, "star");
  changed.number(&Look::liftShadows, "localShadows");
  changed.number(&Look::holdHighlights, "localHighlights");
  if(changed.of(&Look::vibrance))
    objectIn(objectIn(file, "raster"), "grade")["vibrance"] = numberJson(look.vibrance);
}

// What surrounds the scene into the file's `lighting` and its `raster`'s ground (readSurroundings')
void writeSurroundings(const Surroundings& now, const Surroundings* was, Json& file) {
  using Background = Environment::Background;
  const Changed<Environment> environment{now.environment, was ? &was->environment : nullptr, file, "lighting"};
  if(environment.of(&Environment::source) || environment.of(&Environment::image)) {
    constexpr const char* kSources[] = {"studio", "plain", "none", "hdr"};  // Environment::Source's, in its order
    environment.put("envSource", kSources[size_t(now.environment.source)]);
    if(!now.environment.image.empty())
      environment.put("hdri", pathJson(now.environment.image));
  }
  environment.number(&Environment::intensity, "envIntensity");
  environment.number(&Environment::rotationDeg, "envRotation");
  environment.color(&Environment::plainColor, "plainColor");
  environment.named(&Environment::background, "background", [](Background background) {
    return background == Background::Environment ? "environment" :
           background == Background::Blurred     ? "blurred" :
                                                   "color";
  });
  environment.number(&Environment::blur, "backgroundBlur");
  environment.color(&Environment::backgroundColor, "backgroundColor");

  const Changed<Sun> sun{now.sun, was ? &was->sun : nullptr, file, "lighting"};
  sun.flag(&Sun::on, "sunEnabled");
  sun.number(&Sun::intensity, "sunIntensity");
  sun.number(&Sun::azimuthDeg, "sunAzimuth");
  sun.number(&Sun::elevationDeg, "sunElevation");
  sun.color(&Sun::color, "sunColor");
  sun.number(&Sun::softness, "sunShadowSoftness");

  using Mode = Ground::Mode;
  const Changed<Ground> ground{now.ground, was ? &was->ground : nullptr, file, "raster"};
  ground.named(&Ground::mode, "ground", [](Mode mode) {
    return mode == Mode::Floor ? "floor" : mode == Mode::Water ? "water" : mode == Mode::Catcher ? "catcher" : "off";
  });
  ground.color(&Ground::color, "groundColor");
  ground.number(&Ground::roughness, "groundRoughness");
  ground.number(&Ground::fade, "groundFade");
}

// The view as the file's free view (readView's), where it isn't as it was: this app doesn't look
// through a camera prop, so the file then doesn't either
void writeView(const scene::CameraView& view, const scene::CameraView* was, Json& file) {
  if(was && view == *was)
    return;
  Json& out             = objectIn(file, "view");
  out["active"]         = nullptr;
  Json& free            = objectIn(out, "free");
  free["position"]      = vec3Json(view.eye);
  free["target"]        = vec3Json(view.target);
  free["up"]            = vec3Json(glm::vec3(0.0f, 1.0f, 0.0f));  // upright, as it is kept
  Json& lens            = objectIn(free, "lens");
  lens["focalLength"]   = numberJson(view.lens.focalLengthMm);
  lens["dof"]           = view.lens.depthOfField;
  lens["fStop"]         = numberJson(view.lens.fStop);
  lens["focusMode"]     = view.lens.focus == scene::Lens::Focus::Target ? "target" : "manual";
  lens["focusDistance"] = numberJson(view.lens.focusDistanceM);
  lens["blades"]        = view.lens.blades;
  lens["bladeRotation"] = numberJson(view.lens.bladeRotationDeg);
}

// A prop's transform as the file has one (transformOf's): its rotation as a quaternion, x y z w, and
// as its angles
void writeTransform(const scene::Transform& transform, Json& out) {
  out["t"]           = vec3Json(transform.translation);
  const glm::quat& r = transform.rotation;
  out["r"]           = Json::array({numberJson(r.x), numberJson(r.y), numberJson(r.z), numberJson(r.w)});
  out["e"]           = vec3Json(transform.eulerDeg);
  out["s"]           = vec3Json(transform.scale);
}

// A figure's dial or pose value to the old app's five places: std::round(value * 1e5) / 1e5
double placesJson(float value) {
  constexpr double kPlaces = 1e5;
  return std::round(double(value) * kPlaces) / kPlaces;
}

// A DAZ figure's dials as its record's `morphs` holds them; over `was` (the record's), what of it this
// app doesn't read (a value that isn't a number) kept
Json morphsJson(const std::vector<std::pair<std::string, float>>& morphs, const Json* was = nullptr) {
  Json out = Json::object();
  if(was && was->is_object())
    for(const auto& [name, value] : was->items())
      if(!numberOf(&value))
        out[name] = value;
  for(const auto& [name, value] : morphs)
    out[name] = placesJson(value);
  return out;
}

// A DAZ figure's pose as its record's `pose` holds it (the old app's {bone, kind, axis, value}); over
// `was` (the record's), what of it this app doesn't read kept
Json poseJson(const std::vector<SceneProp::PoseValue>& pose, const Json* was = nullptr) {
  Json out = Json::array();
  if(was && was->is_array())
    for(const Json& entry : *was)
      if(!poseValueOf(entry))
        out.push_back(entry);
  for(const SceneProp::PoseValue& value : pose) {
    if(value.axis < 0 || size_t(value.axis) >= std::size(kPoseAxes))
      continue;
    Json entry     = Json::object();
    entry["bone"]  = value.bone;
    entry["kind"]  = kPoseKinds[size_t(value.kind)];
    entry["axis"]  = kPoseAxes[size_t(value.axis)];
    entry["value"] = placesJson(value.value);
    out.push_back(std::move(entry));
  }
  return out;
}

// A record for a prop the file hasn't yet, its keys in the order the app wrote them
Json newRecord(const SceneProp& prop) {
  Json record       = Json::object();
  record["id"]      = prop.id;
  record["kind"]    = prop.kindName;
  record["name"]    = escaped(prop.name);
  record["parent"]  = prop.parent.empty() ? Json(nullptr) : Json(prop.parent);
  record["visible"] = prop.visible;
  writeTransform(prop.transform, record["transform"]);
  if(prop.kind == SceneProp::Kind::Daz && !prop.asset.empty()) {
    // a DAZ asset by its path in the content library, as the app wrote one
    Json source      = Json::object();
    source["path"]   = nullptr;
    source["rel"]    = prop.asset;  // read as it is (readProps)
    source["format"] = "duf";
    record["source"] = std::move(source);
  } else if(!prop.file.empty()) {
    std::string format = prop.file.extension().string();
    std::ranges::transform(format, format.begin(),
                           [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
    Json source      = Json::object();
    source["path"]   = pathJson(prop.file);
    source["rel"]    = nullptr;
    source["format"] = format.empty() ? format : format.substr(1);  // without its dot
    record["source"] = std::move(source);
  }
  if(prop.kind == SceneProp::Kind::Model)
    objectIn(record, "model")["materials"] = Json::object();
  if(prop.kind == SceneProp::Kind::Daz && prop.writesMorphs && !prop.morphs.empty())
    objectIn(record, "figure")["morphs"] = morphsJson(prop.morphs);
  if(prop.kind == SceneProp::Kind::Daz && prop.writesPose && !prop.pose.empty())
    objectIn(record, "figure")["pose"] = poseJson(prop.pose);
  return record;
}

// The props over the file's records (readProps'), each over the next record of its id
void writeProps(const std::vector<SceneProp>& props, Json& file) {
  std::unordered_map<std::string, std::vector<Json>> records;  // each id's, in order
  if(const Json* before = member(file, "props"); before && before->is_array())
    for(const Json& record : *before)
      if(record.is_object())
        records[stringOf(member(record, "id"))].push_back(record);
  std::unordered_map<std::string, size_t> taken;  // of each id's records
  Json                                    out = Json::array();
  for(const SceneProp& prop : props) {
    std::vector<Json>& ofId = records[prop.id];
    const size_t       n    = taken[prop.id]++;
    if(n >= ofId.size()) {
      out.push_back(newRecord(prop));
      continue;
    }
    Json&       record = ofId[n];
    const Json* shown  = member(record, "visible");
    if((!shown || !shown->is_boolean() || shown->get<bool>()) != prop.visible)
      record["visible"] = prop.visible;
    if(transformOf(member(record, "transform")) != prop.transform)
      writeTransform(prop.transform, objectIn(record, "transform"));
    if(prop.kind == SceneProp::Kind::Daz && prop.writesMorphs) {
      Json& figure     = objectIn(record, "figure");
      figure["morphs"] = morphsJson(prop.morphs, member(figure, "morphs"));
    }
    if(prop.kind == SceneProp::Kind::Daz && prop.writesPose) {
      Json& figure   = objectIn(record, "figure");
      figure["pose"] = poseJson(prop.pose, member(figure, "pose"));
    }
    out.push_back(std::move(record));
  }
  file["props"] = std::move(out);
}

// The file to write: the original with the save's parts over it, or a new one
Json sceneJson(const SceneSave& save) {
  Json file = save.original ? save.original->json : Json::object();
  if(!file.is_object())
    file = Json::object();
  if(!save.original) {
    file["version"] = kSceneVersion;
    file["app"]     = "Figure Viewer";
  }
  writeProps(save.props, file);
  writeView(save.stage.view, save.wasView ? &*save.wasView : nullptr, file);
  writeSurroundings(save.stage.surroundings, save.wasSurroundings ? &*save.wasSurroundings : nullptr, file);
  writeLook(save.stage.look, save.wasLook ? &*save.wasLook : nullptr, file);
  return file;
}

}  // namespace

std::filesystem::path findMoved(const std::string& named, const std::filesystem::path& folder) {
  const std::filesystem::path given(named);
  std::error_code             unreadable;  // a place that can't be looked in is passed over
  const auto is = [&](const std::filesystem::path& place) { return std::filesystem::is_regular_file(place, unreadable); };
  if(const std::filesystem::path place = given.is_relative() ? folder / given : given; is(place))
    return place;
  // its ends, the longest first, without its root
  const std::filesystem::path        relative = given.relative_path();
  std::vector<std::filesystem::path> parts(relative.begin(), relative.end());
  for(size_t from = 0; from < parts.size(); ++from) {
    std::filesystem::path end;
    for(size_t i = from; i < parts.size(); ++i)
      end /= parts[i];
    for(std::filesystem::path above = folder; !above.empty(); above = above.parent_path()) {
      if(is(above / end))
        return above / end;
      if(above == above.parent_path())
        break;  // the drive's root
    }
  }
  return {};
}

std::vector<std::string> applyMaterialEdits(scene::Model& model, std::span<const std::pair<std::string, MaterialEdits>> edits) {
  // each material's key: its name, then "#n" for the n-th after the first of it
  std::vector<std::string>                keys;
  std::unordered_map<std::string, size_t> seen;
  for(const scene::Material& material : model.materials) {
    const size_t n = seen[material.name]++;
    keys.push_back(n == 0 ? material.name : std::format("{}#{}", material.name, n));
  }
  std::vector<std::string> notes;
  for(const auto& [key, edit] : edits) {
    const auto at = std::ranges::find(keys, key);
    if(at == keys.end()) {
      notes.push_back(std::format("its material {} isn't there to edit", key));
      continue;
    }
    scene::Material& material = model.materials[size_t(at - keys.begin())];
    if(edit.color)
      material.baseColor = glm::vec4(*edit.color, material.baseColor.w);
    if(edit.roughness)
      material.roughness = *edit.roughness;
    if(edit.metallic)
      material.metallic = *edit.metallic;
    if(edit.specular)
      material.specular = *edit.specular;
    if(edit.normalStrength)
      material.normalScale = *edit.normalStrength;
    if(edit.opacity) {
      material.baseColor.w = *edit.opacity;
      if(*edit.opacity < 1.0f && material.alpha == scene::Material::Alpha::Opaque)
        material.alpha = scene::Material::Alpha::Blend;
    }
    if(edit.alpha)  // over what the opacity made of it
      material.alpha = *edit.alpha;
    if(!edit.unmade.empty()) {
      std::string names;
      for(const std::string& name : edit.unmade)
        names += (names.empty() ? "" : ", ") + name;
      notes.push_back(std::format("its material {}'s edits {} aren't made yet", key, names));
    }
  }
  return notes;
}

SceneFile readSceneFile(const std::filesystem::path& path) {
  SceneFile  out;
  const auto fail = [&](std::string_view what) {
    out       = {};
    out.error = std::format("{}: {}", path.filename().string(), what);
    return out;
  };

  const core::MappedFile file = core::MappedFile::open(path);
  if(!file.ok()) {
    out.error = file.error();
    return out;
  }
  Json json;
  try {
    const auto* text = reinterpret_cast<const char*>(file.bytes().data());
    json             = Json::parse(text, text + file.bytes().size());
  } catch(const Json::parse_error& error) {
    return fail(error.what());
  }
  const auto version = numberOf(member(json, "version"));
  if(!version)
    return fail("it isn't a Figure Viewer scene (no version)");
  if(*version > float(kSceneVersion))
    out.notes.push_back(std::format("it is version {}, newer than this app knows ({}): read as far as it goes", *version, kSceneVersion));

  // whole, so the folders above it can be looked in for what has moved with it
  std::error_code             unresolved;
  const std::filesystem::path folder = std::filesystem::absolute(path, unresolved).parent_path();
  if(const auto subdivision = numberOf(member(json, "subdivision"));
     subdivision && *subdivision == std::floor(*subdivision) && *subdivision >= 0.0f && *subdivision <= float(kMostSubdivision))
    out.subdivision = int(*subdivision);
  readView(json, out);
  readLook(json, out);
  readSurroundings(json, folder, out);
  readProps(json, folder, out);
  readActiveCamera(json, out);
  noteTheRest(json, out);
  out.json = std::make_shared<const SceneJson>(SceneJson{std::move(json)});
  return out;
}

std::expected<std::shared_ptr<const SceneJson>, std::string> writeSceneFile(const std::filesystem::path& path, const SceneSave& save) {
  auto              written = std::make_shared<SceneJson>(SceneJson{sceneJson(save)});
  const std::string text    = written->json.dump(kIndent, ' ', false, Json::error_handler_t::replace);
  const std::string name    = path.filename().string();

  // whole or not at all: beside it first, then in its place, so a failure leaves the file as it was
  std::filesystem::path saving = path;
  saving += kSavingSuffix;
  std::error_code ignored;
  {
    std::ofstream out(saving, std::ios::binary | std::ios::trunc);
    out.write(text.data(), std::streamsize(text.size()));
    out.close();
    if(!out) {
      std::filesystem::remove(saving, ignored);
      return std::unexpected(std::format("{} couldn't be written in {}", name, path.parent_path().string()));
    }
  }
  std::error_code failed;
  std::filesystem::rename(saving, path, failed);
  if(failed) {
    std::filesystem::remove(saving, ignored);
    return std::unexpected(std::format("{} couldn't be written: {}", name, failed.message()));
  }
  return written;
}

}  // namespace fv::io
