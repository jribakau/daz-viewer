#include "engine/io/scene_file.hpp"

#include "engine/core/mapped_file.hpp"
#include "engine/scene/color.hpp"

#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>

namespace fv::io {

namespace {

using Json = nlohmann::json;
using scene::Environment;
using scene::Ground;
using scene::Sun;
using scene::Surroundings;

// The newest scene file version this reader knows (sceneFile.ts's SCENE_VERSION); a newer one is
// read as far as it goes, with a note
constexpr int kSceneVersion = 3;
// A free view's up this close to +Y (the distance between unit vectors) is upright: a saved float's
// noise isn't a lean, and a lean this small wouldn't show
constexpr float kUprightTolerance = 1e-4f;
// "#rrggbb": the hash, then two hex digits a channel
constexpr size_t kHexColorLength = 7;
constexpr int    kHexBase        = 16;
// No bound on a number, and an elevation's bound in degrees
constexpr float kAnyNumber  = std::numeric_limits<float>::max();
constexpr float kRightAngle = 90.0f;
// the most contrast and saturation the old renderer took (fv_lighting.cpp's grade): twice as it is
constexpr float kMostGrade = 2.0f;
// a colour temperature in mireds is this over its kelvin (micro reciprocal degrees); the app's warmth's
// reach either way (fv_lighting.cpp): a strong warming filter is 50
constexpr float kMiredScale = 1e6f;
constexpr float kMostWarmth = 300.0f;
// where a scene file's HDRIs are looked for beside it, once moved: the app's samples' folder of them
constexpr std::string_view kImageFolder = "hdri";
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
  if(const Json* active = member(*view, "active"); active && !active->is_null())
    out.notes.push_back(
        std::format("the view looks through camera {}, which isn't read yet: the free view stands in", active->dump()));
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

// The HDRI a scene file in `folder` names (`named`, UTF-8): where it says, or by its name beside the
// file or in an `hdri` folder there, as the app's samples keep theirs, when it has moved with them.
// Empty when it is in none of those.
std::filesystem::path findImage(const std::string& named, const std::filesystem::path& folder) {
  const std::filesystem::path given(named);
  const std::filesystem::path name = given.filename();
  std::error_code             unreadable;  // a place that can't be looked in is passed over
  for(const std::filesystem::path& place : {given.is_relative() ? folder / given : given, folder / name, folder / kImageFolder / name})
    if(std::filesystem::is_regular_file(place, unreadable))
      return place;
  return {};
}

void readEnvironment(const Json& lighting, const std::filesystem::path& folder, SceneFile& out) {
  using Source = Environment::Source;
  if(const std::string from = stringOf(member(lighting, "envSource")); from == "hdr") {
    const std::string           named = stringOf(member(lighting, "hdri"));
    const std::filesystem::path found = named.empty() ? std::filesystem::path() : findImage(named, folder);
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

void noteTheRest(const Json& file, SceneFile& out) {
  if(const Json* props = member(file, "props"); props && props->is_array() && !props->empty())
    out.notes.push_back(std::format("its {} prop(s) aren't loaded yet: open a glTF of the scene beside it", props->size()));
  // a backdrop of no kind, or "none", is nothing to draw
  if(const Json* backdrop = member(file, "backdrop")) {
    if(const std::string kind = stringOf(member(*backdrop, "kind")); !kind.empty() && kind != "none")
      out.notes.push_back(std::format("its backdrop ({}) isn't drawn yet", kind));
  }
}

}  // namespace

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

  readView(json, out);
  readLook(json, out);
  readSurroundings(json, path.parent_path(), out);
  noteTheRest(json, out);
  return out;
}

}  // namespace fv::io
