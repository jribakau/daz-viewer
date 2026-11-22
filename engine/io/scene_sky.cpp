#include "engine/io/scene_sky.hpp"

#include "engine/scene/sun_path.hpp"

#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <string_view>

namespace fv::io::sky {

namespace {
using scene::Clouds;
using scene::Season;
using scene::Sky;
using scene::Surroundings;

constexpr char kLighting[]           = "lighting";
constexpr char kVisibility[]         = "skyVisibility";
constexpr char kSunTime[]            = "sunTime";
constexpr char kSeason[]             = "sunSeason";
constexpr char kMoon[]               = "moonEnabled";
constexpr char kMoonPhase[]          = "moonPhase";
constexpr char kNight[]              = "nightSky";
constexpr char kExposureFollowsSun[] = "exposureFollowsSun";
constexpr char kCoverage[]           = "cloudCoverage";
constexpr char kThickness[]          = "cloudThickness";
constexpr char kSeed[]               = "cloudSeed";
constexpr char kCloudType[]          = "cloudType";
constexpr char kMid[]                = "cloudMidCoverage";
constexpr char kHigh[]               = "cloudHighCoverage";
constexpr char kDrift[]              = "cloudDrift";
constexpr char kDriftFrom[]          = "cloudDriftFrom";
// the seasons and the low tier's kinds as a file names them, in Season's and Clouds::Kind's orders
constexpr std::array<std::string_view, 3> kSeasons = {"summer", "equinox", "winter"};
constexpr std::array<std::string_view, 3> kKinds   = {"cumulus", "stratocumulus", "stratus"};
// a kind of the one tier there was before the three (the old app's cloudsFromBefore): the mid tier's now
constexpr std::string_view kAltocumulus = "altocumulus";
// the widest an azimuth is read, degrees: any turn, as the old app's sliders wrapped them
constexpr float kAnyAngle = 1e6f;
// the most a seed is: JavaScript's safe integers fit a double, and a uint32_t is what the clouds take
constexpr double kMostSeed = double(std::numeric_limits<uint32_t>::max());
// Room for a float's shortest decimal ("-1.17549435e-38")
constexpr size_t kFloatChars = 32;
// Whole numbers a JSON number holds exactly, as a double does (JavaScript's safe integers): 2^53
constexpr double kExactWhole = 9007199254740992.0;

const Json* member(const Json& object, std::string_view key) {
  if(!object.is_object())
    return nullptr;
  const auto found = object.find(key);
  return found == object.end() ? nullptr : &*found;
}

std::optional<double> numberOf(const Json* value) {
  if(!value || !value->is_number())
    return std::nullopt;
  const double number = value->get<double>();
  return std::isfinite(number) ? std::optional(number) : std::nullopt;
}

// A number the file gives within [min, max]; none for anything else
std::optional<float> numberIn(const Json& lighting, std::string_view key, float min, float max) {
  const std::optional<double> number = numberOf(member(lighting, key));
  return number && *number >= min && *number <= max ? std::optional(float(*number)) : std::nullopt;
}

template <size_t N>
std::optional<size_t> nameOf(const Json* value, const std::array<std::string_view, N>& names) {
  if(!value || !value->is_string())
    return std::nullopt;
  const std::string text = value->get<std::string>();
  for(size_t i = 0; i < N; ++i)
    if(text == names[i])
      return i;
  return std::nullopt;
}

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

// A change of the sky's `field` to `value`
template <class T>
void put(Changes<Surroundings>& changes, T Sky::* field, T value) {
  changes.add([field, value](Surroundings& s) { s.sky.*field = value; });
}
}  // namespace

void read(const Json& lighting, Changes<Surroundings>& changes) {
  if(!lighting.is_object() || lighting.empty())
    return;  // a block of nothing changes nothing
  // the air: the atmosphere's own where a file is from before it
  put(changes, &Sky::visibilityKm, numberIn(lighting, kVisibility, 0.0f, Sky::kClearestKm).value_or(0.0f));

  // the clock: an hour, or none for a sun placed by hand
  if(const Json* time = member(lighting, kSunTime); time && time->is_null())
    put(changes, &Sky::hour, std::optional<float>());
  else if(const auto hour = numberIn(lighting, kSunTime, float(scene::kFirstHour), float(scene::kLastHour)))
    put(changes, &Sky::hour, std::optional<float>(*hour));
  if(const auto season = nameOf(member(lighting, kSeason), kSeasons))
    put(changes, &Sky::season, Season(*season));

  if(const Json* on = member(lighting, kMoon); on && on->is_boolean())
    put(changes, &Sky::moon, on->get<bool>());
  if(const auto phase = numberIn(lighting, kMoonPhase, 0.0f, 1.0f))
    put(changes, &Sky::moonPhase, *phase);
  if(const Json* on = member(lighting, kNight); on && on->is_boolean())
    put(changes, &Sky::night, on->get<bool>());
  // the old app's exposure followed the sun only where the file says so
  const Json* follows = member(lighting, kExposureFollowsSun);
  put(changes, &Sky::exposureFollowsSun, follows && follows->is_boolean() && follows->get<bool>());

  // the clouds: a clear sky's where the file says nothing of them
  Clouds clouds;
  clouds.coverage = numberIn(lighting, kCoverage, 0.0f, 1.0f).value_or(0.0f);
  clouds.thicknessKm = numberIn(lighting, kThickness, Clouds::kThinnestKm, Clouds::kThickestKm).value_or(Clouds::kCumulusKm);
  clouds.mid          = numberIn(lighting, kMid, 0.0f, 1.0f).value_or(0.0f);
  clouds.high         = numberIn(lighting, kHigh, 0.0f, 1.0f).value_or(0.0f);
  clouds.driftKmh     = numberIn(lighting, kDrift, 0.0f, Clouds::kFastestDriftKmh).value_or(0.0f);
  clouds.driftFromDeg = numberIn(lighting, kDriftFrom, -kAnyAngle, kAnyAngle).value_or(Clouds::kDefaultDriftFromDeg);
  const std::optional<double> seed = numberOf(member(lighting, kSeed));
  clouds.seed                      = seed && *seed >= 0.0 && *seed <= kMostSeed ? uint32_t(*seed) : 0u;
  const Json* type                 = member(lighting, kCloudType);
  if(const auto kind = nameOf(type, kKinds))
    clouds.kind = Clouds::Kind(*kind);
  else if(type && type->is_string() && type->get<std::string>() == kAltocumulus) {
    // a file from before the tiers: its altocumulus at the cover it had, the low tier clear
    clouds.mid         = clouds.coverage;
    clouds.coverage    = 0.0f;
    clouds.thicknessKm = Clouds::kCumulusKm;
  }
  put(changes, &Sky::clouds, clouds);

  // and the clock read off the sun's height, as the old app's setLighting kept it
  changes.add([](Surroundings& s) { s.sky.hour = scene::followElevation(s.sun, s.sky); });
}

void write(const Sky& now, const Sky* was, Json& file) {
  if(was && now == *was)
    return;
  if(!file.is_object())
    file = Json::object();
  Json& lighting = file[kLighting];
  if(!lighting.is_object())
    lighting = Json::object();
  const auto changed = [&](auto Sky::* field) { return !was || !(now.*field == was->*field); };
  if(changed(&Sky::visibilityKm))
    lighting[kVisibility] = numberJson(now.visibilityKm);
  if(changed(&Sky::hour))
    lighting[kSunTime] = now.hour ? numberJson(*now.hour) : Json(nullptr);
  if(changed(&Sky::season))
    lighting[kSeason] = kSeasons[size_t(now.season)];
  if(changed(&Sky::moon))
    lighting[kMoon] = now.moon;
  if(changed(&Sky::moonPhase))
    lighting[kMoonPhase] = numberJson(now.moonPhase);
  if(changed(&Sky::night))
    lighting[kNight] = now.night;
  if(changed(&Sky::exposureFollowsSun))
    lighting[kExposureFollowsSun] = now.exposureFollowsSun;
  const Clouds& c       = now.clouds;
  const Clouds* before  = was ? &was->clouds : nullptr;
  const auto    differs = [&](auto Clouds::* field) { return !before || !(c.*field == before->*field); };
  if(differs(&Clouds::coverage))
    lighting[kCoverage] = numberJson(c.coverage);
  if(differs(&Clouds::thicknessKm))
    lighting[kThickness] = numberJson(c.thicknessKm);
  if(differs(&Clouds::seed))
    lighting[kSeed] = c.seed;
  if(differs(&Clouds::kind))
    lighting[kCloudType] = kKinds[size_t(c.kind)];
  if(differs(&Clouds::mid))
    lighting[kMid] = numberJson(c.mid);
  if(differs(&Clouds::high))
    lighting[kHigh] = numberJson(c.high);
  if(differs(&Clouds::driftKmh))
    lighting[kDrift] = numberJson(c.driftKmh);
  if(differs(&Clouds::driftFromDeg))
    lighting[kDriftFrom] = numberJson(c.driftFromDeg);
}

}  // namespace fv::io::sky
