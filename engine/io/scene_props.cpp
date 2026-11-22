#include "engine/io/scene_props.hpp"

#include "engine/scene/color.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>

namespace fv::io::props {

namespace {
using scene::Light;

// the record's parts, and their fields in the order the old app wrote them (fv_host_impl.hpp's
// lightJson, FvView::lensJson)
constexpr char kLight[]          = "light";
constexpr char kCamera[]         = "camera";
constexpr char kType[]           = "type";
constexpr char kColor[]          = "color";
constexpr char kIntensity[]      = "intensity";
constexpr char kRadius[]         = "radius";
constexpr char kInner[]          = "inner";
constexpr char kOuter[]          = "outer";
constexpr char kGroup[]          = "group";
constexpr char kFocalLength[]    = "focalLength";
constexpr char kDof[]            = "dof";
constexpr char kFStop[]          = "fStop";
constexpr char kFocusMode[]      = "focusMode";
constexpr char kFocusDistance[]  = "focusDistance";
constexpr char kBlades[]         = "blades";
constexpr char kBladeRotation[]  = "bladeRotation";
constexpr char kFlash[]          = "flash";
constexpr char kLocked[]         = "locked";
constexpr char kTargetDistance[] = "targetDistance";
constexpr char kMix[]            = "mix";
constexpr char kOn[]             = "on";
constexpr char kStops[]          = "stops";
constexpr char kTint[]           = "tint";
// a light's types as a file names them, in Light::Type's order
constexpr const char* kTypes[] = {"point", "spot", "directional"};
// a camera's focus as a file names it, in Lens::Focus's order
constexpr const char* kFocusModes[] = {"target", "manual"};
// what links a new light to: everything (the old app's LightProp defaults)
constexpr char kAll[] = "all";
// The widest a spot's cone may be, radians from its axis: a quarter turn (glTF's bound)
constexpr float kWidestCone = 1.57079633f;
// "#rrggbb": the hash, then two hex digits a channel
constexpr size_t kHexColorLength = 7;
constexpr int    kHexBase        = 16;
constexpr int    kHexDigits      = 6;
// Whole numbers a JSON number holds exactly, as a double does (JavaScript's safe integers): 2^53
constexpr double kExactWhole = 9007199254740992.0;
// Room for a float's shortest decimal ("-1.17549435e-38")
constexpr size_t kFloatChars = 32;

const Json* member(const Json& object, std::string_view key) {
  if(!object.is_object())
    return nullptr;
  const auto found = object.find(key);
  return found == object.end() ? nullptr : &*found;
}

std::optional<float> numberOf(const Json* value) {
  if(!value || !value->is_number())
    return std::nullopt;
  const double number = value->get<double>();
  if(!std::isfinite(number) || std::abs(number) > double(std::numeric_limits<float>::max()))
    return std::nullopt;
  return float(number);
}

std::string stringOf(const Json* value) {
  return value && value->is_string() ? value->get<std::string>() : std::string();
}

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

// `value` as the shortest decimal that reads back as it, a whole one as a whole number (scene_file.cpp's)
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

Json hexJson(const glm::vec3& linear) {
  return std::format("#{:0{}x}", scene::srgbFromLinear(linear), kHexDigits);
}

// The radius a file gives a light, which its size is read from (lightOf's): a directional light's a
// sun's of that radius at the sun's distance, in km, as the old renderer read it
float radiusOf(const Light& light) {
  return light.type == Light::Type::Directional ? float(std::tan(double(light.size)) * Light::kSunDistanceKm) : light.size;
}

Json lightJson(const Light& light, uint8_t group) {
  Json out           = Json::object();
  out[kType]         = kTypes[size_t(light.type)];
  out[kColor]        = hexJson(light.color);
  out[kIntensity]    = numberJson(light.intensity);
  out[kRadius]       = numberJson(radiusOf(light));
  out[kInner]        = numberJson(light.innerCone);
  out[kOuter]        = numberJson(light.outerCone);
  out["litMode"]     = kAll;
  out["litProps"]    = Json::array();
  out["shadowMode"]  = kAll;
  out["shadowProps"] = Json::array();
  out[kGroup]        = group;
  return out;
}

void writeLight(const SceneProp& prop, Json& record) {
  if(!prop.light)
    return;
  Json* out = record.is_object() ? &record[kLight] : nullptr;
  if(!out || !out->is_object()) {
    record[kLight] = lightJson(*prop.light, prop.lightGroup);
    return;
  }
  // each field over the record's where it reads otherwise
  const Light& now = *prop.light;
  const Light  was = lightOf(&*out);
  if(was.type != now.type)
    (*out)[kType] = kTypes[size_t(now.type)];
  if(scene::srgbFromLinear(was.color) != scene::srgbFromLinear(now.color))
    (*out)[kColor] = hexJson(now.color);
  if(was.intensity != now.intensity)
    (*out)[kIntensity] = numberJson(now.intensity);
  if(was.size != now.size || was.type != now.type)
    (*out)[kRadius] = numberJson(radiusOf(now));
  if(was.outerCone != now.outerCone)
    (*out)[kOuter] = numberJson(now.outerCone);
  if(was.innerCone != now.innerCone)
    (*out)[kInner] = numberJson(now.innerCone);
  if(groupOf(&*out) != prop.lightGroup)
    (*out)[kGroup] = prop.lightGroup;
}

void writeCamera(const SceneProp& prop, Json& record) {
  if(!prop.camera)
    return;
  using Lens                     = scene::Lens;
  const SceneProp::Camera& now   = *prop.camera;
  Json*                    out   = &record[kCamera];
  const bool               fresh = !out->is_object();
  const SceneProp::Camera  was   = fresh ? SceneProp::Camera{} : cameraOf(out);
  if(fresh)
    *out = Json::object();
  const auto put = [&](const char* key, bool changed, Json value) {
    if(fresh || changed)
      (*out)[key] = std::move(value);
  };
  put(kFocalLength, was.lens.focalLengthMm != now.lens.focalLengthMm, numberJson(now.lens.focalLengthMm));
  put(kDof, was.lens.depthOfField != now.lens.depthOfField, now.lens.depthOfField);
  put(kFStop, was.lens.fStop != now.lens.fStop, numberJson(now.lens.fStop));
  put(kFocusMode, was.lens.focus != now.lens.focus, kFocusModes[size_t(now.lens.focus)]);
  put(kFocusDistance, was.lens.focusDistanceM != now.lens.focusDistanceM, numberJson(now.lens.focusDistanceM));
  put(kBlades, was.lens.blades != now.lens.blades, now.lens.blades);
  put(kBladeRotation, was.lens.bladeRotationDeg != now.lens.bladeRotationDeg, numberJson(now.lens.bladeRotationDeg));
  if(fresh)
    (*out)[kFlash] = 0;  // none: this app has no flash yet
  put(kLocked, was.locked != now.locked, now.locked);
  put(kTargetDistance, was.targetDistance != now.targetDistance, numberJson(now.targetDistance));
  static_assert(size_t(Lens::Focus::Distance) + 1 == std::size(kFocusModes));
}
}  // namespace

void readLens(const Json& lens, scene::Lens& to) {
  using Lens = scene::Lens;
  if(const Json* on = member(lens, kDof); on && on->is_boolean())
    to.depthOfField = on->get<bool>();
  if(const auto fStop = numberOf(member(lens, kFStop)); fStop && *fStop > 0.0f)
    to.fStop = *fStop;
  if(const std::string mode = stringOf(member(lens, kFocusMode)); mode == kFocusModes[0] || mode == kFocusModes[1])
    to.focus = mode == kFocusModes[0] ? Lens::Focus::Target : Lens::Focus::Distance;
  if(const auto distance = numberOf(member(lens, kFocusDistance)); distance && *distance >= Lens::kNearestFocusM)
    to.focusDistanceM = *distance;
  if(const auto blades = numberOf(member(lens, kBlades)); blades && *blades >= 0.0f && *blades <= float(Lens::kMostBlades))
    to.blades = int(*blades);
  if(const auto rotation = numberOf(member(lens, kBladeRotation)))
    to.bladeRotationDeg = *rotation;
}

Light lightOf(const Json* record) {
  Light light;
  if(!record || !record->is_object())
    return light;
  const std::string type = stringOf(member(*record, kType));
  light.type             = type == kTypes[size_t(Light::Type::Spot)]        ? Light::Type::Spot :
                           type == kTypes[size_t(Light::Type::Directional)] ? Light::Type::Directional :
                                                                              Light::Type::Point;
  if(const auto rgb = hexColorOf(member(*record, kColor)))
    light.color = scene::linearFromSrgb(*rgb);
  if(const auto intensity = numberOf(member(*record, kIntensity)); intensity && *intensity >= 0.0f)
    light.intensity = *intensity;
  const float radius = std::max(numberOf(member(*record, kRadius)).value_or(0.0f), 0.0f);
  light.size         = light.type == Light::Type::Directional ? Light::directionalSize(radius) : radius;
  if(const auto outer = numberOf(member(*record, kOuter)); outer && *outer >= 0.0f)
    light.outerCone = std::min(*outer, kWidestCone);
  if(const auto inner = numberOf(member(*record, kInner)); inner && *inner >= 0.0f)
    light.innerCone = std::min(*inner, light.outerCone);
  return light;
}

uint8_t groupOf(const Json* record) {
  const auto group = record ? numberOf(member(*record, kGroup)) : std::nullopt;
  return group && *group >= 0.0f && *group < float(scene::LightMix::kLampGroups) && *group == std::floor(*group) ?
             uint8_t(*group) :
             0;
}

SceneProp::Camera cameraOf(const Json* record) {
  SceneProp::Camera camera{.targetDistance = scene::kDefaultTargetDistance};
  if(!record || !record->is_object())
    return camera;
  if(const auto focalLength = numberOf(member(*record, kFocalLength)); focalLength && *focalLength > 0.0f)
    camera.lens.focalLengthMm = *focalLength;
  readLens(*record, camera.lens);
  if(const auto target = numberOf(member(*record, kTargetDistance)); target && *target > 0.0f)
    camera.targetDistance = *target;
  if(const Json* locked = member(*record, kLocked); locked && locked->is_boolean())
    camera.locked = locked->get<bool>();
  return camera;
}

void write(const SceneProp& prop, Json& record) {
  if(!record.is_object())
    return;
  static_assert(std::size(kTypes) == size_t(Light::Type::Directional) + 1);
  if(prop.kind == SceneProp::Kind::Light)
    writeLight(prop, record);
  if(prop.kind == SceneProp::Kind::Camera)
    writeCamera(prop, record);
}

void readMix(const Json& lighting, Changes<scene::Surroundings>& changes) {
  const Json* mix = member(lighting, kMix);
  if(!mix || !mix->is_object())
    return;
  using Group = scene::LightMix::Group;
  for(size_t g = 0; g < scene::LightMix::kGroups; ++g) {
    const Json* level = member(*mix, scene::LightMix::kNames[g]);
    if(!level || !level->is_object())
      continue;
    const Group group = Group(g);
    if(const Json* on = member(*level, kOn); on && on->is_boolean())
      changes.add([group, on = on->get<bool>()](scene::Surroundings& s) { s.mix[group].on = on; });
    if(const auto stops = numberOf(member(*level, kStops)))
      changes.add([group, stops = std::clamp(*stops, -scene::MixLevel::kMostStops, scene::MixLevel::kMostStops)](
                      scene::Surroundings& s) { s.mix[group].stops = stops; });
    if(const auto tint = hexColorOf(member(*level, kTint)))
      changes.add([group, tint = scene::linearFromSrgb(*tint)](scene::Surroundings& s) { s.mix[group].tint = tint; });
  }
}

void writeMix(const scene::LightMix& mix, const scene::LightMix* was, Json& file) {
  if(was && mix == *was)
    return;
  if(!file.is_object())
    file = Json::object();
  Json& lighting = file["lighting"];
  if(!lighting.is_object())
    lighting = Json::object();
  Json out = Json::object();
  for(size_t g = 0; g < scene::LightMix::kGroups; ++g) {
    const scene::MixLevel& level                 = mix.levels[g];
    Json                   entry                 = Json::object();
    entry[kOn]                                   = level.on;
    entry[kStops]                                = numberJson(level.stops);
    entry[kTint]                                 = hexJson(level.tint);
    out[std::string(scene::LightMix::kNames[g])] = std::move(entry);
  }
  lighting[kMix] = std::move(out);
}

}  // namespace fv::io::props
