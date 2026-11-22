#include "engine/io/scene_weather.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <string_view>

namespace fv::io::weather {

namespace {
using scene::Ground;
using scene::Haze;
using scene::Rain;
using scene::SkinRain;
using scene::Surroundings;

constexpr char kLighting[]       = "lighting";
constexpr char kRaster[]         = "raster";
constexpr char kHazeOn[]         = "hazeEnabled";
constexpr char kHazeVisibility[] = "hazeVisibility";
constexpr char kHazeGlow[]       = "hazeGlow";
constexpr char kHazeHeight[]     = "hazeHeight";
constexpr char kHazePatches[]    = "hazePatches";
constexpr char kRainOn[]         = "rainEnabled";
constexpr char kRainRate[]       = "rainRate";
constexpr char kRainWind[]       = "rainWind";
constexpr char kRainFalling[]    = "rainFalling";
constexpr char kGround[]         = "ground";
constexpr char kGroundWet[]      = "groundWater";
constexpr char kGroundRipples[]  = "groundRipples";
constexpr char kGroundDepth[]    = "groundDepth";
constexpr char kGroundWaves[]    = "groundWaves";
constexpr char kFigureRain[]     = "rain";
constexpr char kSkinOn[]         = "on";
constexpr char kSkinAmount[]     = "amount";
constexpr char kSkinTime[]       = "time";
constexpr char kSkinDried[]      = "dried";
constexpr char kSkinSeed[]       = "seed";
// the ground's modes as a file names them
constexpr std::string_view kGroundModes[] = {"floor", "water", "catcher", "off"};
// the most a seed is: JavaScript's safe integers fit a double, and a uint32_t is what the rain takes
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
std::optional<float> numberIn(const Json& object, std::string_view key, float min, float max) {
  const std::optional<double> number = numberOf(member(object, key));
  return number && *number >= min && *number <= max ? std::optional(float(*number)) : std::nullopt;
}

std::optional<bool> flagOf(const Json& object, std::string_view key) {
  const Json* value = member(object, key);
  return value && value->is_boolean() ? std::optional(value->get<bool>()) : std::nullopt;
}

// A float as the shortest decimal that reads back as it, a whole number as an integer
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

// `object`'s `key`, made an object if it is anything else
Json& objectIn(Json& object, const char* key) {
  if(!object.is_object())
    object = Json::object();
  Json& at = object[key];
  if(!at.is_object())
    at = Json::object();
  return at;
}

template <class Part, class T>
void put(Changes<Surroundings>& changes, Part Surroundings::* part, T Part::* field, T value) {
  changes.add([part, field, value](Surroundings& s) { (s.*part).*field = value; });
}

// What changed of a part of the surroundings since `was`, written to the file's `section`, made once
// something goes in it: each value that isn't as it was, every one without a `was`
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
  void number(float T::* field, const char* key) const {
    if(of(field))
      objectIn(file, section)[key] = numberJson(now.*field);
  }
  void flag(bool T::* field, const char* key) const {
    if(of(field))
      objectIn(file, section)[key] = now.*field;
  }
};
}  // namespace

void read(const Json& lighting, Changes<Surroundings>& changes) {
  if(!lighting.is_object() || lighting.empty())
    return;  // a block of nothing changes nothing
  // the haze: clear air where the file is from before it
  Haze haze;
  haze.on = flagOf(lighting, kHazeOn).value_or(false);
  haze.visibilityM = numberIn(lighting, kHazeVisibility, Haze::kLeastM, Haze::kMostM).value_or(Haze::kDefaultVisibilityM);
  haze.glow    = numberIn(lighting, kHazeGlow, 0.0f, Haze::kMostGlow).value_or(Haze::kDefaultGlow);
  haze.heightM = numberIn(lighting, kHazeHeight, 0.0f, Haze::kMostHeightM).value_or(0.0f);
  haze.patches = numberIn(lighting, kHazePatches, 0.0f, 1.0f).value_or(0.0f);
  put(changes, &Surroundings::haze, &Haze::on, haze.on);
  put(changes, &Surroundings::haze, &Haze::visibilityM, haze.visibilityM);
  put(changes, &Surroundings::haze, &Haze::glow, haze.glow);
  put(changes, &Surroundings::haze, &Haze::heightM, haze.heightM);
  put(changes, &Surroundings::haze, &Haze::patches, haze.patches);

  // the rain: what the file says of it (a rate of 0, as the old renderer's topic had it off, isn't one)
  if(const auto on = flagOf(lighting, kRainOn))
    put(changes, &Surroundings::rain, &Rain::on, *on);
  if(const auto rate = numberIn(lighting, kRainRate, 0.0f, Rain::kMostMmH); rate && *rate > 0.0f)
    put(changes, &Surroundings::rain, &Rain::rateMmH, *rate);
  if(const auto wind = numberIn(lighting, kRainWind, 0.0f, Rain::kMostWindMs))
    put(changes, &Surroundings::rain, &Rain::windMs, *wind);
  if(const auto falling = flagOf(lighting, kRainFalling))
    put(changes, &Surroundings::rain, &Rain::falling, *falling);
}

void readGround(const Json& raster, Changes<Surroundings>& changes) {
  // the ground as the app wrote it, by a mode it knows: else nothing of it is read
  const Json* mode  = member(raster, kGround);
  const bool  known = mode && mode->is_string() && std::ranges::any_of(kGroundModes, [&](std::string_view name) {
                       return mode->get<std::string>() == name;
                      });
  if(!known)
    return;
  // a file from before water on the ground: dry, the water's defaults
  put(changes, &Surroundings::ground, &Ground::wet, numberIn(raster, kGroundWet, 0.0f, 1.0f).value_or(0.0f));
  put(changes, &Surroundings::ground, &Ground::ripples,
      numberIn(raster, kGroundRipples, 0.0f, 1.0f).value_or(Ground::kDefaultRipples));
  put(changes, &Surroundings::ground, &Ground::depthM,
      numberIn(raster, kGroundDepth, Ground::kShallowestM, Ground::kDeepestM).value_or(Ground::kDefaultDepthM));
  put(changes, &Surroundings::ground, &Ground::waves, numberIn(raster, kGroundWaves, 0.0f, 1.0f).value_or(Ground::kDefaultWaves));
}

void write(const Surroundings& now, const Surroundings* was, Json& file) {
  if(!file.is_object())
    file = Json::object();
  const Changed<Haze> haze{now.haze, was ? &was->haze : nullptr, file, kLighting};
  haze.flag(&Haze::on, kHazeOn);
  haze.number(&Haze::visibilityM, kHazeVisibility);
  haze.number(&Haze::glow, kHazeGlow);
  haze.number(&Haze::heightM, kHazeHeight);
  haze.number(&Haze::patches, kHazePatches);
  const Changed<Rain> rain{now.rain, was ? &was->rain : nullptr, file, kLighting};
  rain.flag(&Rain::on, kRainOn);
  rain.number(&Rain::rateMmH, kRainRate);
  rain.number(&Rain::windMs, kRainWind);
  rain.flag(&Rain::falling, kRainFalling);
  const Changed<Ground> ground{now.ground, was ? &was->ground : nullptr, file, kRaster};
  ground.number(&Ground::wet, kGroundWet);
  ground.number(&Ground::ripples, kGroundRipples);
  ground.number(&Ground::depthM, kGroundDepth);
  ground.number(&Ground::waves, kGroundWaves);
}

std::optional<SkinRain> readSkinRain(const Json& figure) {
  const Json* rain = member(figure, kFigureRain);
  if(!rain || !rain->is_object())
    return std::nullopt;
  const std::optional<bool> on = flagOf(*rain, kSkinOn);
  if(!on)
    return std::nullopt;  // a block without its switch is dropped, as the old app dropped it
  SkinRain read;
  read.on = *on;
  if(const auto amount = numberOf(member(*rain, kSkinAmount)))
    read.amount = float(*amount);
  if(const auto time = numberOf(member(*rain, kSkinTime)))
    read.timeS = float(*time);
  if(const auto dried = numberOf(member(*rain, kSkinDried)))
    read.driedS = float(*dried);
  if(const auto seed = numberOf(member(*rain, kSkinSeed)); seed && *seed >= 0.0 && *seed <= kMostSeed && *seed == std::trunc(*seed))
    read.seed = uint32_t(*seed);
  return read.clamped();
}

void writeSkinRain(const SceneProp& prop, Json& record) {
  if(!prop.writesRain || prop.kind != SceneProp::Kind::Daz)
    return;
  if(!prop.rain) {
    // a dry skin: the record's rain goes, as the old app read none
    if(const auto figure = record.find("figure"); figure != record.end() && figure->is_object())
      figure->erase(kFigureRain);
    return;
  }
  Json& rain        = objectIn(objectIn(record, "figure"), kFigureRain);
  rain[kSkinOn]     = prop.rain->on;
  rain[kSkinAmount] = numberJson(prop.rain->amount);
  rain[kSkinTime]   = numberJson(prop.rain->timeS);
  rain[kSkinDried]  = numberJson(prop.rain->driedS);
  rain[kSkinSeed]   = prop.rain->seed;
}

}  // namespace fv::io::weather
