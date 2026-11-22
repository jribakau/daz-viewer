#pragma once

#include "engine/scene/sky.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace fv::scene {

struct Sun;
struct Surroundings;

/// The physical sky's sun by the clock (the old app's sunPath.ts): where it stands at a time of day in
/// a season at a mid latitude, the moon's place by the same clock, and the exposure that keeps a figure
/// readable as the light goes. The sun's two angles stay what the renderer is given; the hour is the
/// sky's (Sky::hour), kept true to the elevation (followElevation).
///
/// The arc turns with the azimuth: the hour says how high the sun is and how far along its arc, the
/// azimuth where round the figure that puts it. Sun time: noon is when it is highest. Every function
/// takes the place's latitude, kLatitudeDeg unless a planet stands the figures elsewhere on it.

/// Degrees north: a mid latitude, where noon stands at 68 degrees in summer and 22 in winter
inline constexpr double kLatitudeDeg = 45.0;
/// Civil twilight's end, degrees: past it the sky is all but dark; where the dial's day arc and the
/// day's stops end
inline constexpr double kTwilightDeg = -6.0;
/// The clock's range, hours: the whole day, its night too, when the moon may be the sky's light
inline constexpr double kFirstHour = 0.0;
inline constexpr double kLastHour  = 24.0;
inline constexpr double kNoon      = 12.0;

/// The sun's declination in a season, degrees
double declinationDeg(Season season);

/// The sun (or another body) at an hour: its elevation, and `swing`, its azimuth from where it stands at
/// noon, positive in the afternoon; degrees
struct SunAt {
  double elevation = 0.0;
  double swing     = 0.0;
};
/// The sun at a sun-time `hour` (12 noon)
SunAt sunAt(double hour, Season season, double latitudeDeg = kLatitudeDeg);
/// The hour the sun stands at `elevationDeg` before noon (`morning`) or after; none when it never does in
/// that season
std::optional<double> hourAt(double elevationDeg, Season season, bool morning, double latitudeDeg = kLatitudeDeg);
/// The clock's range in a season: from the blue hour before sunrise to the one after sunset
struct DayRange {
  double first = 0.0;
  double last  = 0.0;
};
DayRange dayRange(Season season, double latitudeDeg = kLatitudeDeg);

/// A stop of the day the Light tab offers (the old app's TIME_STOPS): a clock hour, or the sun's
/// elevation on one side of the day
struct TimeStop {
  const char* id;
  const char* label;
  const char* title;
  double      hour      = -1.0;  ///< an hour; < 0: by `elevation` instead
  double      elevation = 0.0;   ///< degrees, on the `morning` side or the evening's
  bool        morning   = false;
};
/// Dawn, morning, noon, afternoon, golden hour, sunset, blue hour and night
std::span<const TimeStop> timeStops();
/// A stop's hour in a season
double stopHour(const TimeStop& stop, Season season, double latitudeDeg = kLatitudeDeg);
/// The stop of this `id` ("golden"); none for an id that isn't one
const TimeStop* findStop(std::string_view id);

/// Sun time as a clock reads it: "17:05", midnight "0:00"
std::string clockText(double hour);
/// A typed time back to hours: "17:30", "17" or "17.5"; none when it is none of those
std::optional<double> parseClock(std::string_view text);

/// The sun put at `hour` (clamped to the clock's range) in `season` (the old app's sunPatch): the new
/// height, and the azimuth turned by the arc's swing between the two times, so the arc keeps its place
/// round the figure. From a sun placed by hand (no hour) the azimuth stays and the sun only rises or
/// sinks to the hour's height. Sets the sky's hour and season too.
void putSunAt(Sun& sun, Sky& sky, double hour, Season season, double latitudeDeg = kLatitudeDeg);
/// The hour to keep once the elevation may have moved (a drag of Elevation, an undo, a scene file): the
/// same while it matches, else the hour that height comes at on the same side of noon (the afternoon for
/// a sun that had none), else none: the sun is higher, or lower, than it gets in that season
std::optional<float> followElevation(const Sun& sun, const Sky& sky, double latitudeDeg = kLatitudeDeg);
/// The clock's hour for a lighting: its hour, or for a sun placed by hand the hour its height comes at in
/// the afternoon, or midnight under the horizon past where the season takes it (noon above it)
double clockHour(const Sun& sun, const Sky& sky, double latitudeDeg = kLatitudeDeg);

/// The sky's turn by the clock, as the night sky takes it: the sidereal time, the right ascension on the
/// meridian, degrees (the sun's own plus its hour angle); and `turn`, the azimuth the meridian's south
/// lies at in the scene, the sun's arc's turn (putSunAt)
struct SkyTurn {
  double siderealTime = 0.0;
  double turn         = 0.0;
};
SkyTurn skyTurn(const Sun& sun, const Sky& sky, double latitudeDeg = kLatitudeDeg);

/// The moon at a sun-time hour, in a season, at a phase (0 new, 0.5 full): its elevation and swing as the
/// sun's (sunAt). It travels the sun's path through the year (the ecliptic, its own 5 degree tilt left
/// out), as far east of the sun as its phase says: a full moon rises at sunset and stands highest at
/// midnight, a first quarter is highest at sunset, a new moon goes with the sun.
SunAt moonAt(double hour, Season season, double phase, double latitudeDeg = kLatitudeDeg);
/// A phase's name: New, Waxing crescent, First quarter, Waxing gibbous, Full and so on round
const char* moonPhaseName(double phase);
/// The phases the Light tab names
struct NamedPhase {
  double      phase;
  const char* label;
};
std::span<const NamedPhase> namedPhases();

/// Where the moon stands and what it gives (moonPlace)
struct MoonPlace {
  double azimuth    = 0.0;  ///< degrees, as the sun's
  double elevation  = 0.0;
  double phaseAngle = 0.0;    ///< the angle at the moon between the sun and the Earth, degrees: 0 full, 180 new
  double share      = 0.0;    ///< its light against the sun's (moon::lightShare)
  bool   light      = false;  ///< it is the sky's light: up, and its light beats what is left of the twilight
};
/// The physical sky's moon as the clock places it, turned with the sun's arc; none when the environment
/// isn't the physical sky or its moon is off
std::optional<MoonPlace> moonPlace(const Surroundings& surroundings, double latitudeDeg = kLatitudeDeg);

/// The physical sky's light on a figure at a sun `elevationDeg`, against the built-in studio's (1: the
/// same), measured on a white ball on a 20% floor (the old app's SKY_LIGHT); `sunOn` false: the sky's
/// alone, as in a shade
double skyLight(double elevationDeg, bool sunOn = true);
/// A moonless night's light on the figure as skyLight has it: its sky's glow (NIGHT_GLOW_LIGHT)
inline constexpr double kNightGlowLight = 7.5e-9;

/// The physical sky's meter (the old app's skyMeter): `figure`, what the exposure is multiplied by for the
/// light reaching the figure (the sun going down, or off as in a shade, where a camera would meter again),
/// less the dimming dusk keeps; and `k`, that held back as the sun goes behind the figure, so the glow
/// behind it keeps its colour. Never below 1, so full daylight is as it is; 1 and 1 for every other
/// environment and while the exposure doesn't follow the sun. A camera in front of the figure is taken; a
/// background of a colour shows no sky to hold back for.
struct SkyMeter {
  double k      = 1.0;
  double figure = 1.0;
};
SkyMeter skyMeter(const Surroundings& surroundings, double latitudeDeg = kLatitudeDeg);
/// What the exposure is multiplied by under the physical sky (skyMeter's `k`)
double sunExposure(const Surroundings& surroundings, double latitudeDeg = kLatitudeDeg);
/// Of a clear sky's light on the figure, the share the sky gives rather than the sun, at this sun (the
/// old app's skyShare): what a cloud over the sun leaves. 1 with the sun off, or under the horizon; by
/// moonlight the moon's.
double skyShare(const Surroundings& surroundings, double latitudeDeg = kLatitudeDeg);

}  // namespace fv::scene
