#include "engine/io/scene_backdrop.hpp"

#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <string>
#include <string_view>

namespace fv::io::backdrop {

namespace {

using scene::Backdrop;
using scene::BackdropBody;

/// The kinds' names in a file, in Backdrop::Kind's order
constexpr std::array<std::string_view, 4> kKinds = {"none", "meadow", "forest", "planet"};
/// A body's kinds' names, in BackdropBody::Kind's order
constexpr std::array<std::string_view, 2> kBodyKinds = {"rock", "gas"};
/// "#rrggbb": a hash and six hex digits
constexpr size_t kHexColorChars = 7;
constexpr int    kHexBase       = 16;

const Json* member(const Json& object, std::string_view key) {
  if(!object.is_object())
    return nullptr;
  const auto found = object.find(key);
  return found == object.end() ? nullptr : &*found;
}

std::optional<double> numberOf(const Json* value) {
  if(!value || !value->is_number())
    return std::nullopt;
  const double v = value->get<double>();
  return std::isfinite(v) ? std::optional(v) : std::nullopt;
}

std::optional<uint32_t> colorOf(const Json* value) {
  if(!value || !value->is_string())
    return std::nullopt;
  const std::string& text = value->get_ref<const std::string&>();
  if(text.size() != kHexColorChars || text[0] != '#')
    return std::nullopt;
  uint32_t rgb = 0;
  for(size_t i = 1; i < text.size(); ++i) {
    const char c     = text[i];
    const int  digit = c >= '0' && c <= '9' ? c - '0' :
                       c >= 'a' && c <= 'f' ? c - 'a' + 10 :
                       c >= 'A' && c <= 'F' ? c - 'A' + 10 :
                                              -1;
    if(digit < 0)
      return std::nullopt;
    rgb = rgb * kHexBase + uint32_t(digit);
  }
  return rgb;
}

/// Whole numbers a JSON number holds exactly, as a double does (JavaScript's safe integers): 2^53
constexpr double kExactWhole = 9007199254740992.0;

/// A number as the old app's JSON.stringify wrote it: a whole one as a whole number
Json numberJson(double value) {
  if(value == std::trunc(value) && std::abs(value) < kExactWhole)
    return int64_t(value);
  return value;
}

std::string colorJson(uint32_t rgb) {
  return std::format("#{:06x}", rgb & 0xffffffu);
}

/// A body from its object: each value within its range, what it leaves out the default's (the old app's readBody)
BackdropBody bodyOf(const Json& value) {
  BackdropBody b;
  if(const auto v = numberOf(member(value, "radius")))
    b.radiusKm = *v;
  if(const auto v = numberOf(member(value, "distance")))
    b.distanceKm = *v;
  if(const auto v = numberOf(member(value, "azimuth")))
    b.azimuthDeg = *v;
  if(const auto v = numberOf(member(value, "elevation")))
    b.elevationDeg = *v;
  if(const auto v = colorOf(member(value, "color")))
    b.color = *v;
  if(const Json* kind = member(value, "kind"); kind && kind->is_string() && kind->get_ref<const std::string&>() == kBodyKinds[1])
    b.kind = BackdropBody::Kind::Gas;
  return b.held();
}

Json bodyJson(const BackdropBody& b) {
  return Json{{"radius", numberJson(b.radiusKm)},    {"distance", numberJson(b.distanceKm)},
              {"azimuth", numberJson(b.azimuthDeg)}, {"elevation", numberJson(b.elevationDeg)},
              {"color", colorJson(b.color)},         {"kind", kBodyKinds[size_t(b.kind)]}};
}

Json bodiesJson(const std::vector<BackdropBody>& bodies) {
  Json out = Json::array();
  for(const BackdropBody& b : bodies)
    out.push_back(bodyJson(b));
  return out;
}

/// What of `record` (the record, or the raster's keys under the record's names) is a backdrop's values
Backdrop readRecord(const Json& record) {
  Backdrop b;
  if(const Json* kind = member(record, "kind"); kind && kind->is_string())
    for(size_t k = 0; k < kKinds.size(); ++k)
      if(kind->get_ref<const std::string&>() == kKinds[k])
        b.kind = Backdrop::Kind(k);
  if(const auto v = numberOf(member(record, "seed")))
    b.seed = int(std::lround(scene::BackdropRange{0.0, double(Backdrop::kSeeds)}.held(*v)));
  const auto number = [&](const char* key, double& to) {
    if(const auto v = numberOf(member(record, key)))
      to = *v;
  };
  number("size", b.size);
  number("density", b.density);
  number("relief", b.relief);
  number("air", b.air);
  if(const Json* mature = member(record, "mature"); mature && mature->is_boolean())
    b.mature = mature->get<bool>();
  number("wind", b.wind);
  number("windFrom", b.windFrom);
  number("radius", b.radiusKm);
  number("sea", b.sea);
  number("waves", b.waves);
  number("places", b.places);
  if(const Json* planet = member(record, "planet"); planet && planet->is_string())
    b.planet = planet->get<std::string>();
  if(const Json* bodies = member(record, "bodies"); bodies && bodies->is_array()) {
    b.bodies.clear();
    for(const Json& body : *bodies) {
      if(b.bodies.size() == Backdrop::kMostBodies)
        break;
      b.bodies.push_back(bodyOf(body));
    }
  }
  return b.held();
}

/// The record's names for the raster's keys (kRasterKeys' order)
constexpr std::array<const char*, std::size(kRasterKeys)> kRecordKeys = {"kind",     "seed",   "size",   "density",
                                                                         "relief",   "air",    "mature", "wind",
                                                                         "windFrom", "radius", "sea",    "waves",
                                                                         "places",   "planet", "bodies"};

/// The backdrop a file's raster holds, as a record, or none
std::optional<Json> fromRaster(const Json& file) {
  const Json* raster = member(file, "raster");
  if(!raster || !member(*raster, kRasterKeys[0]))
    return std::nullopt;
  Json record = Json::object();
  for(size_t k = 0; k < std::size(kRasterKeys); ++k)
    if(const Json* value = member(*raster, kRasterKeys[k]))
      record[kRecordKeys[k]] = *value;
  return record;
}

Json wholeJson(const Backdrop& b) {
  return Json{{"kind", kKinds[size_t(b.kind)]},
              {"seed", b.seed},
              {"size", numberJson(b.size)},
              {"density", numberJson(b.density)},
              {"relief", numberJson(b.relief)},
              {"air", numberJson(b.air)},
              {"mature", b.mature},
              {"wind", numberJson(b.wind)},
              {"windFrom", numberJson(b.windFrom)},
              {"radius", numberJson(b.radiusKm)},
              {"sea", numberJson(b.sea)},
              {"waves", numberJson(b.waves)},
              {"places", numberJson(b.places)},
              {"planet", b.planet},
              {"bodies", bodiesJson(b.bodies)}};
}

}  // namespace

Backdrop read(const Json& file) {
  if(const Json* record = member(file, "backdrop"); record && record->is_object())
    return readRecord(*record);
  if(const std::optional<Json> old = fromRaster(file))
    return readRecord(*old);
  return Backdrop{};
}

void write(const Backdrop& now, const Backdrop* was, Json& file) {
  if(!file.is_object())
    file = Json::object();
  Json* record = file.contains("backdrop") && file["backdrop"].is_object() ? &file["backdrop"] : nullptr;
  if(record && was && now == *was)
    return;  // as the file has it
  if(!record) {
    // a file from before the record (its raster's keys), or with none: written whole, as the old app wrote
    // one, unless it is what the file reads as (a file with none: nothing round the scene)
    if(now == (was ? *was : read(file)) && !fromRaster(file))
      return;
    file["backdrop"] = wholeJson(now);
  } else {
    Json&      out     = *record;
    const auto changed = [&](auto Backdrop::* field) { return !was || !(now.*field == was->*field); };
    if(changed(&Backdrop::kind))
      out["kind"] = kKinds[size_t(now.kind)];
    if(changed(&Backdrop::seed))
      out["seed"] = now.seed;
    const auto number = [&](double Backdrop::* field, const char* key) {
      if(changed(field))
        out[key] = numberJson(now.*field);
    };
    number(&Backdrop::size, "size");
    number(&Backdrop::density, "density");
    number(&Backdrop::relief, "relief");
    number(&Backdrop::air, "air");
    if(changed(&Backdrop::mature))
      out["mature"] = now.mature;
    number(&Backdrop::wind, "wind");
    number(&Backdrop::windFrom, "windFrom");
    number(&Backdrop::radiusKm, "radius");
    number(&Backdrop::sea, "sea");
    number(&Backdrop::waves, "waves");
    number(&Backdrop::places, "places");
    if(changed(&Backdrop::planet))
      out["planet"] = now.planet;
    if(changed(&Backdrop::bodies))
      out["bodies"] = bodiesJson(now.bodies);
  }
  // the raster keeps none of it now (the old app's withoutBackdrop)
  if(file.contains("raster") && file["raster"].is_object())
    for(const char* key : kRasterKeys)
      file["raster"].erase(key);
}

}  // namespace fv::io::backdrop
