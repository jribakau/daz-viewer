#include "engine/scene/sun_path.hpp"

#include "engine/scene/moon.hpp"
#include "engine/scene/surroundings.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <numbers>
#include <utility>

namespace fv::scene {

namespace {
constexpr double kRad = std::numbers::pi / 180.0;
// the sun's declination at the solstices (the obliquity of the ecliptic), degrees
constexpr double kObliquityDeg = 23.44;
// degrees of the sun's hour angle an hour
constexpr double kDegreesPerHour = 15.0;
constexpr double kFullTurnDeg    = 360.0;
constexpr double kHalfTurnDeg    = 180.0;
constexpr double kMinutesPerHour = 60.0;
constexpr int    kMinutesPerDay  = 24 * 60;
// the tolerance within which a sun is at its hour's height, degrees
constexpr double kSameElevationDeg = 1e-3;
// the moon's phases by name, an eighth of the cycle each, from new
constexpr std::array<const char*, 8> kPhaseNames = {"New",  "Waxing crescent", "First quarter", "Waxing gibbous",
                                                    "Full", "Waning gibbous",  "Last quarter",  "Waning crescent"};

double deg(double radians) {
  return radians / kRad;
}

// Degrees into -180 to 180, as JavaScript's % has it (the old app's wrap)
double wrap(double d) {
  return std::fmod(std::fmod(d + kHalfTurnDeg, kFullTurnDeg) + kFullTurnDeg, kFullTurnDeg) - kHalfTurnDeg;
}

// The sun's place on its yearly path in a season, degrees: the summer solstice, the spring equinox, the
// winter solstice
double sunLongitude(Season season) {
  constexpr double kSummer = 90.0, kEquinox = 0.0, kWinter = 270.0;
  return season == Season::Summer ? kSummer : season == Season::Equinox ? kEquinox : kWinter;
}

// A place on the sun's yearly path, degrees along it, as right ascension and declination, degrees
struct Equatorial {
  double ra  = 0.0;
  double dec = 0.0;
};
Equatorial equatorial(double longitude) {
  const double l = longitude * kRad, e = kObliquityDeg * kRad;
  return {deg(std::atan2(std::sin(l) * std::cos(e), std::cos(l))), deg(std::asin(std::sin(e) * std::sin(l)))};
}

// A body at hour angle `h` and declination `delta` (radians), seen from latitude `phi`: its elevation and swing
SunAt bodyAt(double h, double delta, double phi) {
  return {deg(std::asin(std::sin(phi) * std::sin(delta) + std::cos(phi) * std::cos(delta) * std::cos(h))),
          deg(std::atan2(std::sin(h), std::cos(h) * std::sin(phi) - std::tan(delta) * std::cos(phi)))};
}

glm::dvec3 unit(double azimuth, double elevation) {
  const double a = azimuth * kRad, e = elevation * kRad;
  return {std::cos(e) * std::sin(a), std::sin(e), std::cos(e) * std::cos(a)};
}

// A table of points in rising x: straight between them, its ends beyond them (the old app's along)
template <size_t N>
double along(const std::array<std::pair<double, double>, N>& table, double x) {
  if(x <= table.front().first)
    return table.front().second;
  for(size_t i = 1; i < N; ++i)
    if(x <= table[i].first) {
      const auto [x0, y0] = table[i - 1];
      const auto [x1, y1] = table[i];
      return y0 + (y1 - y0) * (x - x0) / (x1 - x0);
    }
  return table.back().second;
}
template <size_t N>
std::array<std::pair<double, double>, N> logs(std::array<std::pair<double, double>, N> table) {
  for(auto& [x, y] : table)
    y = std::log(y);
  return table;
}

// The light the physical sky and its sun (at the default strength, kTableSun) put on a white diffuse ball
// standing on a 20% grey floor, by the sun's elevation: the mean of the ball lit from the camera's side and
// from behind, path-traced on the old renderer's Earth atmosphere, 2026-11-02. Past -8 the measured slope
// (a decade every two degrees) is carried on to astronomical night, where it stops: the night without a
// moon is the moon's to light.
constexpr std::array<std::pair<double, double>, 22> kSkyLight = {{
    {-18, 1.2e-10}, {-15, 4e-9},    {-12, 1.3e-7},  {-10, 1.4e-6}, {-8, 1.404e-5}, {-6, 1.486e-4},
    {-4, 9.98e-4},  {-2, 5.145e-3}, {-1, 1.007e-2}, {0, 1.866e-2}, {1, 3.891e-2},  {2, 8.04e-2},
    {4, 0.2001},    {6, 0.3242},    {10, 0.5197},   {15, 0.6642},  {20, 0.7406},   {30, 0.7963},
    {45, 0.7814},   {60, 0.7331},   {75, 0.6836},   {90, 0.6631},
}};
// The sky alone, its sun off (Open shade): the same ball, on a floor in the shade too. Under the horizon
// the sun gives nothing, so the two are one there.
constexpr std::array<std::pair<double, double>, 22> kShadeLight = {{
    {-18, 1.2e-10}, {-15, 4e-9},    {-12, 1.3e-7},  {-10, 1.4e-6}, {-8, 1.404e-5}, {-6, 1.486e-4},
    {-4, 9.98e-4},  {-2, 5.145e-3}, {-1, 1.007e-2}, {0, 1.85e-2},  {1, 3.204e-2},  {2, 5.083e-2},
    {4, 9.521e-2},  {6, 0.1366},    {10, 0.1929},   {15, 0.2232},  {20, 0.2315},   {30, 0.2293},
    {45, 0.2221},   {60, 0.2225},   {75, 0.2187},   {90, 0.2171},
}};
// The built-in studio's light on the same ball and floor
constexpr double kStudioLight = 0.615;
// How much darker than the studio the picture is let to get, in stops, by the sun's elevation: three at
// night, two at the end of twilight, half a stop at sunset, none by day, so dusk and night still read as
// they are
constexpr std::array<std::pair<double, double>, 4> kDimming = {{{-18, 3}, {-6, 2}, {0, 0.5}, {10, 0}}};
// The sky behind a figure lit from straight behind, as a camera in front of it at eye level sees it: the
// median of the sky half of the frame, at exposure 1. Brightest with the sun 10-20 degrees up behind; at
// dusk 5-12 times the light on the side of the figure the camera sees, why a sunset metered for the
// figure washes its sky out.
constexpr std::array<std::pair<double, double>, 15> kBacklitSky = {{
    {-6, 1.187e-3},
    {-4, 5.913e-3},
    {-2, 2.337e-2},
    {-1, 4.624e-2},
    {0, 9.707e-2},
    {1, 0.1944},
    {2, 0.3359},
    {4, 0.6954},
    {6, 1.08},
    {10, 1.715},
    {15, 1.981},
    {20, 1.785},
    {30, 1.148},
    {45, 0.6028},
    {68.4, 0.403},
}};
// The brightest the sky behind the figure is let to get, at exposure 1: past it the tone curve washes a
// sunset's orange out to pink and white
constexpr double kSkyCeiling = 0.5;
// The sun's strength the tables were measured at (the renderer's own sun, unscaled)
constexpr double kTableSun = 2.2;
// a body counts toward the meter once higher than this, degrees: its glow before it rises
constexpr double kRisingDeg = -2.0;
// a moonless night is kept two stops darker past astronomical twilight's -12 over the next six degrees
constexpr double kMoonlessStops   = 2.0;
constexpr double kMoonlessFromDeg = -12.0;
constexpr double kMoonlessOverDeg = 6.0;

const auto kSkyLog     = logs(kSkyLight);
const auto kShadeLog   = logs(kShadeLight);
const auto kBacklitLog = logs(kBacklitSky);

constexpr std::array<TimeStop, 8> kStops = {{
    {"dawn", "Dawn", "First light: the sun 2° under the horizon, the sky alone lights the figure", -1.0, -2.0, true},
    {"morning", "Morning", "9 in the morning", 9.0},
    {"noon", "Noon", "The sun at its highest", 12.0},
    {"afternoon", "Afternoon", "3 in the afternoon", 15.0},
    {"golden", "Golden hour", "The sun 6° up in the evening: warm, low and long-shadowed", -1.0, 6.0, false},
    {"sunset", "Sunset", "The sun 1° up, about to go: red, raking light", -1.0, 1.0, false},
    {"blue", "Blue hour", "The sun 4° under the horizon: a cool, even sky light and no shadows", -1.0, -4.0, false},
    {"night", "Night", "Midnight: the moon lights the scene when it is up (its phase under Moon)", 24.0},
}};
constexpr std::array<NamedPhase, 4> kNamedPhases = {{{0.0, "New"}, {0.25, "First quarter"}, {0.5, "Full"}, {0.75, "Last quarter"}}};

bool isSky(const Surroundings& s) {
  return s.environment.source == Environment::Source::Sky;
}
}  // namespace

double declinationDeg(Season season) {
  return season == Season::Summer ? kObliquityDeg : season == Season::Equinox ? 0.0 : -kObliquityDeg;
}

SunAt sunAt(double hour, Season season, double latitudeDeg) {
  return bodyAt(kDegreesPerHour * (hour - kNoon) * kRad, declinationDeg(season) * kRad, latitudeDeg * kRad);
}

std::optional<double> hourAt(double elevationDeg, Season season, bool morning, double latitudeDeg) {
  const double phi = latitudeDeg * kRad, delta = declinationDeg(season) * kRad;
  const double cosH = (std::sin(elevationDeg * kRad) - std::sin(phi) * std::sin(delta)) / (std::cos(phi) * std::cos(delta));
  if(!(cosH >= -1.0 && cosH <= 1.0))
    return std::nullopt;
  const double h = deg(std::acos(cosH)) / kDegreesPerHour;
  return morning ? kNoon - h : kNoon + h;
}

DayRange dayRange(Season season, double latitudeDeg) {
  return {hourAt(kTwilightDeg, season, true, latitudeDeg).value_or(kFirstHour),
          hourAt(kTwilightDeg, season, false, latitudeDeg).value_or(kLastHour)};
}

std::span<const TimeStop> timeStops() {
  return kStops;
}

double stopHour(const TimeStop& stop, Season season, double latitudeDeg) {
  if(stop.hour >= 0.0)
    return stop.hour;
  return hourAt(stop.elevation, season, stop.morning, latitudeDeg).value_or(kNoon);
}

const TimeStop* findStop(std::string_view id) {
  const auto found = std::ranges::find_if(kStops, [id](const TimeStop& s) { return id == s.id; });
  return found == kStops.end() ? nullptr : &*found;
}

std::string clockText(double hour) {
  const int minutes = int(std::lround(hour * kMinutesPerHour)) % kMinutesPerDay;
  return std::format("{}:{:02}", minutes / int(kMinutesPerHour), minutes % int(kMinutesPerHour));
}

std::optional<double> parseClock(std::string_view text) {
  while(!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
    text.remove_prefix(1);
  while(!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
    text.remove_suffix(1);
  if(text.empty())
    return std::nullopt;
  const auto number = [](std::string_view part) -> std::optional<double> {
    double value             = 0.0;
    const auto [end, failed] = std::from_chars(part.data(), part.data() + part.size(), value);
    return failed == std::errc() && end == part.data() + part.size() && std::isfinite(value) ? std::optional(value) : std::nullopt;
  };
  if(const size_t colon = text.find(':'); colon != std::string_view::npos) {
    // "h:mm": one or two digits each side
    const std::string_view h = text.substr(0, colon), m = text.substr(colon + 1);
    const auto             digits = [](std::string_view part) {
      return !part.empty() && part.size() <= 2 && std::ranges::all_of(part, [](char c) { return c >= '0' && c <= '9'; });
    };
    if(!digits(h) || !digits(m))
      return std::nullopt;
    const double minutes = *number(m);
    return minutes < kMinutesPerHour ? std::optional(*number(h) + minutes / kMinutesPerHour) : std::nullopt;
  }
  return number(text);
}

void putSunAt(Sun& sun, Sky& sky, double hour, Season season, double latitudeDeg) {
  const double time = std::clamp(hour, kFirstHour, kLastHour);
  const SunAt  to   = sunAt(time, season, latitudeDeg);
  const double from = sky.hour ? sunAt(*sky.hour, sky.season, latitudeDeg).swing : to.swing;
  sky.hour          = float(time);
  sky.season        = season;
  sun.elevationDeg  = float(to.elevation);
  sun.azimuthDeg    = float(wrap(sun.azimuthDeg + to.swing - from));
}

std::optional<float> followElevation(const Sun& sun, const Sky& sky, double latitudeDeg) {
  if(sky.hour && std::abs(sunAt(*sky.hour, sky.season, latitudeDeg).elevation - sun.elevationDeg) < kSameElevationDeg)
    return sky.hour;
  const std::optional<double> hour = hourAt(sun.elevationDeg, sky.season, sky.hour && *sky.hour < kNoon, latitudeDeg);
  return hour ? std::optional(float(*hour)) : std::nullopt;
}

double clockHour(const Sun& sun, const Sky& sky, double latitudeDeg) {
  if(sky.hour)
    return *sky.hour;
  return hourAt(sun.elevationDeg, sky.season, false, latitudeDeg).value_or(sun.elevationDeg < 0.0f ? kLastHour : kNoon);
}

SkyTurn skyTurn(const Sun& sun, const Sky& sky, double latitudeDeg) {
  const double hour = clockHour(sun, sky, latitudeDeg);
  const double time = equatorial(sunLongitude(sky.season)).ra + kDegreesPerHour * (hour - kNoon);
  return {wrap(time), wrap(sun.azimuthDeg - sunAt(hour, sky.season, latitudeDeg).swing)};
}

SunAt moonAt(double hour, Season season, double phase, double latitudeDeg) {
  const Equatorial sun  = equatorial(sunLongitude(season));
  const Equatorial moon = equatorial(sunLongitude(season) + kFullTurnDeg * phase);
  // its hour angle: the sun's, less how far east of the sun it stands
  const double h = (kDegreesPerHour * (hour - kNoon) - (moon.ra - sun.ra)) * kRad;
  return bodyAt(h, moon.dec * kRad, latitudeDeg * kRad);
}

const char* moonPhaseName(double phase) {
  const double cycle = std::fmod(std::fmod(phase, 1.0) + 1.0, 1.0);
  return kPhaseNames[size_t(std::lround(cycle * double(kPhaseNames.size()))) % kPhaseNames.size()];
}

std::span<const NamedPhase> namedPhases() {
  return kNamedPhases;
}

std::optional<MoonPlace> moonPlace(const Surroundings& s, double latitudeDeg) {
  if(!isSky(s) || !s.sky.moon)
    return std::nullopt;
  const double hour = clockHour(s.sun, s.sky, latitudeDeg);
  const SunAt  m    = moonAt(hour, s.sky.season, s.sky.moonPhase, latitudeDeg);
  MoonPlace    place;
  place.azimuth   = wrap(s.sun.azimuthDeg + m.swing - sunAt(hour, s.sky.season, latitudeDeg).swing);
  place.elevation = m.elevation;
  // the phase angle from where the two stand, as the renderer works it out
  const double c = std::clamp(glm::dot(unit(s.sun.azimuthDeg, s.sun.elevationDeg), unit(place.azimuth, m.elevation)), -1.0, 1.0);
  place.phaseAngle = kHalfTurnDeg - deg(std::acos(c));
  place.share      = moon::lightShare(place.phaseAngle);
  place.light      = m.elevation > 0.0 && place.share * skyLight(m.elevation) > skyLight(s.sun.elevationDeg);
  return place;
}

double skyLight(double elevationDeg, bool sunOn) {
  return std::exp(sunOn ? along(kSkyLog, elevationDeg) : along(kShadeLog, elevationDeg)) / kStudioLight;
}

SkyMeter skyMeter(const Surroundings& s, double latitudeDeg) {
  if(!isSky(s) || !s.sky.exposureFollowsSun)
    return {};
  const double elevation = s.sun.elevationDeg;
  // the moon's light beside the twilight's: all of it once it is the sky's light, its sky's alone before
  const std::optional<MoonPlace> moon = moonPlace(s, latitudeDeg);
  const double moonLight = moon && moon->elevation > kRisingDeg ? moon->share * skyLight(moon->elevation, moon->light) : 0.0;
  const double glow  = s.sky.night && elevation < 0.0 ? kNightGlowLight : 0.0;
  const double light = skyLight(elevation, s.sun.on) + moonLight + glow;
  // a night without the moon's light is lit by its sky alone, as bright as the figure it lights: two
  // stops more of the dark keep it a night's sky, stars on it
  const bool   moonLit = moon && moon->light;
  const double moonless =
      glow > 0.0 && !moonLit ? kMoonlessStops * std::clamp((-elevation + kMoonlessFromDeg) / kMoonlessOverDeg, 0.0, 1.0) : 0.0;
  const double figure = std::max(1.0, std::exp2(-(along(kDimming, elevation) + moonless)) / light);
  // by moonlight the figure is metered as it is: a moon's glow round it is no sunset to keep
  if(moonLit)
    return {figure, figure};
  // 0 with the sun beside the figure or in front of it, 1 straight behind
  const double behind  = s.environment.background == Environment::Background::Color ?
                             0.0 :
                             std::pow(std::max(0.0, -std::cos(s.sun.azimuthDeg * kRad)), 2.0);
  const double ceiling = kSkyCeiling / std::exp(along(kBacklitLog, elevation));
  const double k       = std::max(1.0, std::pow(figure, 1.0 - behind) * std::pow(std::min(figure, ceiling), behind));
  return {k, figure};
}

double sunExposure(const Surroundings& s, double latitudeDeg) {
  return skyMeter(s, latitudeDeg).k;
}

double skyShare(const Surroundings& s, double latitudeDeg) {
  // by moonlight, the moon's direct light against its sky's, as a sun's at its height would be
  if(const std::optional<MoonPlace> moon = moonPlace(s, latitudeDeg); moon && moon->light) {
    const double sky = skyLight(moon->elevation, false);
    return std::min(1.0, sky / std::max(sky, skyLight(moon->elevation)));
  }
  const double elevation = s.sun.elevationDeg;
  if(!s.sun.on || elevation <= 0.0)
    return 1.0;
  const double sky = skyLight(elevation, false);
  const double sun = std::max(0.0, skyLight(elevation) - sky) * (s.sun.intensity / kTableSun);
  return sky + sun > 0.0 ? std::min(1.0, sky / (sky + sun)) : 1.0;
}

}  // namespace fv::scene
