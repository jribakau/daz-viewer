#include "engine/daz/light.hpp"

#include "engine/daz/library.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <numbers>
#include <optional>

namespace fv::daz {

namespace {

// what an extra block holding a node's channels is
constexpr std::string_view kNodeChannels = "studio_node_channels";
// Iray's light channels, by id
constexpr std::string_view kPhotometric  = "Photometric Mode";
constexpr std::string_view kFlux         = "Flux";
constexpr std::string_view kIntensity    = "Intensity";
constexpr std::string_view kColor        = "Color";
constexpr std::string_view kTemperature  = "Temperature";
constexpr std::string_view kGeometry     = "Light Geometry";
constexpr std::string_view kWidth        = "Width";
constexpr std::string_view kHeight       = "Height";
constexpr std::string_view kTwoSided     = "Two Sided";
constexpr std::string_view kSpread       = "Spread Angle";
constexpr std::string_view kSoftness     = "Shadow Softness";
constexpr std::string_view kIllumination = "Illumination";
constexpr std::string_view kVisible      = "Visible";
constexpr std::string_view kProfile      = "Light Profile";  // a file channel: an IES photometric web
// Light Geometry's values: a point, then Iray's area lights
enum class Geometry : int { Point = 0, Rectangle = 1, Disc = 2, Sphere = 3, Cylinder = 4 };
// Illumination's value for a light that lights nothing
constexpr int kIlluminationOff = 0;
// DAZ's defaults where a light leaves a channel out: Iray's temperature, a spot's spread (degrees)
constexpr double kDefaultTemperature  = 6500.0;
constexpr double kDefaultSpreadDeg    = 60.0;
constexpr double kCentimetresPerMetre = 100.0;
constexpr double kQuarterTurn         = std::numbers::pi / 2.0;

// A channel's value: a number, a yes or no (1 or 0), or a colour; none for anything else
std::optional<glm::dvec3> valueOf(Element value) {
  double               number = 0.0;
  bool                 on     = false;
  simdjson::dom::array rgb;
  if(value.get_double().get(number) == simdjson::SUCCESS)
    return glm::dvec3(number);
  if(value.get_bool().get(on) == simdjson::SUCCESS)
    return glm::dvec3(on ? 1.0 : 0.0);
  if(value.get_array().get(rgb) != simdjson::SUCCESS || rgb.size() < 3)
    return std::nullopt;
  glm::dvec3 color(0.0);
  for(size_t i = 0; i < 3; ++i)
    (void)rgb.at(i).get_double().get(color[glm::length_t(i)]);
  return color;
}

// A light's channels, each source's over the last's: its extra blocks' (by id), and the top-level
// fields DSON gives a light (on, color), under the ids of the channels they stand for
struct LightChannels {
  std::map<std::string, glm::dvec3, std::less<>>  values;
  std::map<std::string, std::string, std::less<>> files;  // a file channel's library path, by id; empty: none
  std::string                                     kind;   // "point", "spot" or "directional", by the field it has

  void take(Element source) {
    for(const std::string_view field : {"point", "spot", "directional"})
      if(member(source, field))
        kind = field;
    if(const auto on = member(source, "on"))
      if(const auto value = valueOf(*on))
        values[std::string(kVisible)] = *value;
    if(const auto color = member(source, "color"))
      if(const auto value = valueOf(*color))
        values[std::string(kColor)] = *value;
    simdjson::dom::array extras;
    if(const auto extra = member(source, "extra"); !extra || extra->get_array().get(extras) != simdjson::SUCCESS)
      return;
    for(const Element block : extras) {
      simdjson::dom::array channels;
      if(textOf(block, "type") != kNodeChannels || !member(block, "channels")
         || member(block, "channels")->get_array().get(channels) != simdjson::SUCCESS)
        continue;
      for(const Element holder : channels) {
        const auto channel = member(holder, "channel");
        if(!channel)
          continue;
        const auto value = member(*channel, "current_value") ? member(*channel, "current_value") : member(*channel, "value");
        std::string_view file;
        if(value && textOf(*channel, "type") == "file" && value->get_string().get(file) == simdjson::SUCCESS)
          files[std::string(textOf(*channel, "id"))] = std::string(file);
        else if(const auto read = value ? valueOf(*value) : std::nullopt)
          values[std::string(textOf(*channel, "id"))] = *read;
      }
    }
  }
  std::optional<double> number(std::string_view id) const {
    const auto found = values.find(id);
    return found == values.end() ? std::nullopt : std::optional<double>(found->second.x);
  }
  std::optional<glm::dvec3> color(std::string_view id) const {
    const auto found = values.find(id);
    return found == values.end() ? std::nullopt : std::optional<glm::dvec3>(found->second);
  }
  // a file channel's library path, decoded, without its leading slash; empty for none
  std::string file(std::string_view id) const {
    const auto found = files.find(id);
    if(found == files.end())
      return {};
    std::string path = decodeUri(found->second);
    std::ranges::replace(path, '\\', '/');
    const size_t start = path.find_first_not_of('/');
    return start == std::string::npos ? std::string() : path.substr(start);
  }
};

}  // namespace

glm::vec3 blackbody(float kelvin) {
  if(!(kelvin >= 1.0f))
    return glm::vec3(1.0f);
  // math::blackbody as the MDL SDK evaluates it (libmdlrt.cpp's mdl_blackbody, Copyright NVIDIA
  // Corporation, BSD-3-Clause): X/Y and Z/Y of the spectrum as rational functions of T, at Y = 1,
  // to linear Rec. 709; the old renderer's temperatureTint
  constexpr double kColdest = 500.0;  // the fit's floor
  const double     t = std::max(double(kelvin), kColdest), t2 = t * t, t3 = t2 * t, t4 = t2 * t2;
  const auto fit = [&](double a, double b, double c, double d, double e, double f, double g, double h, double i, double j) {
    return (a + b * t + c * t2 + d * t3 + e * t4) / (f + g * t + h * t2 + i * t3 + j * t4);
  };
  const double x = fit(1.0, -1.44688464e+11, 3.65139181e+08, -5.24496810e+04, 7.03428125e+01, 1.0, -3.89910067e+10,
                       7.73122653e+07, 1.99017054e+04, 6.78027157e+01);
  const double z = fit(1.0, -1.39076125e+11, 6.08958603e+08, -8.68632924e+05, 4.08263556e+02, -8.56817534e+03,
                       -9.49412452e+11, 2.40214241e+09, 1.47983610e+05, 1.81111205e+02);
  return {float(std::max(0.0, 3.2406 * x - 1.5372 - 0.4986 * z)), float(std::max(0.0, -0.9689 * x + 1.8758 + 0.0415 * z)),
          float(std::max(0.0, 0.0557 * x - 0.2040 + 1.0570 * z))};
}

std::expected<scene::Light, std::string> readLight(std::span<const Element> sources, const LightProfileReader& profiles) {
  LightChannels channels;
  for(const Element source : sources)
    channels.take(source);
  if(channels.number(kVisible).value_or(1.0) == 0.0 || int(channels.number(kIllumination).value_or(1.0)) == kIlluminationOff)
    return std::unexpected("it is off");
  if(channels.number(kPhotometric).value_or(0.0) == 0.0)
    return std::unexpected("it isn't photometric (a 3Delight light's brightness has no unit to take)");
  const auto flux = channels.number(kFlux);
  if(!flux)
    return std::unexpected("it has no flux");
  using Type              = scene::Light::Type;
  const double     lumens = std::max(*flux * channels.number(kIntensity).value_or(1.0), 0.0);
  const glm::dvec3 color  = channels.color(kColor).value_or(glm::dvec3(1.0));
  scene::Light     light;
  light.color = glm::vec3(color) * blackbody(float(channels.number(kTemperature).value_or(kDefaultTemperature)));
  if(channels.kind == "directional") {
    light.type      = Type::Directional;
    light.intensity = float(lumens * kScenePerNit);  // an illuminance, lux
    return light;
  }
  const bool   spot     = channels.kind == "spot";
  const auto   geometry = Geometry(int(channels.number(kGeometry).value_or(0.0)));
  const double width    = std::max(channels.number(kWidth).value_or(0.0), 0.0) / kCentimetresPerMetre;
  const double height   = std::max(channels.number(kHeight).value_or(0.0), 0.0) / kCentimetresPerMetre;
  // a spot's cone, half its spread
  const double cone =
      std::clamp(channels.number(kSpread).value_or(kDefaultSpreadDeg) * 0.5 * std::numbers::pi / 180.0, 0.0, kQuarterTurn);
  light.type      = spot ? Type::Spot : Type::Point;
  light.outerCone = float(cone);
  light.innerCone = 0.0f;
  double candela  = lumens / (4.0 * std::numbers::pi);  // even all round
  switch(geometry) {
    case Geometry::Rectangle:
    case Geometry::Disc: {
      // a panel lights ahead of it as cos (Lambert's): its peak is the flux over pi, a side's
      const double area = geometry == Geometry::Rectangle ? width * height : std::numbers::pi * width * height / 4.0;
      light.size        = float(std::sqrt(area / std::numbers::pi));
      if(channels.number(kTwoSided).value_or(0.0) != 0.0) {
        light.type = Type::Point;
        candela    = lumens / (2.0 * std::numbers::pi);
      } else {
        light.type      = Type::Spot;
        light.outerCone = float(spot ? cone : kQuarterTurn);
        candela         = lumens / std::numbers::pi;
      }
      break;
    }
    case Geometry::Sphere:
    case Geometry::Cylinder:
      light.size = float(width / 2.0);
      break;
    default:
      light.size = float(std::max(channels.number(kSoftness).value_or(0.0), 0.0) / kCentimetresPerMetre);
      // a point's photometric web: its flux spread as the web has it, its peak the light's intensity
      if(const std::string file = channels.file(kProfile); !file.empty() && profiles)
        if(auto profile = profiles(file); profile && profile->solidAngle() > 0.0f) {
          candela       = lumens / double(profile->solidAngle());
          light.profile = std::move(profile);
        }
      break;
  }
  light.intensity = float(candela * kScenePerNit);
  return light;
}

}  // namespace fv::daz
