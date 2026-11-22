#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace fv::scene {

/// A range a backdrop's value is held within (the old renderer's fv_backdrop_state.cpp applyPatch)
struct BackdropRange {
  double from = 0.0;
  double to   = 1.0;
  /// `value` held within the range
  double held(double value) const { return value < from ? from : value > to ? to : value; }
};

/// Another body in a planet's sky, a moon or a planet of its own (the old app's BackdropBody): a sphere
/// where the figures see it, lit by the sun. It stands there, and nothing orbits yet.
struct BackdropBody {
  /// What it is made of: rock, dark plains among bright highlands; or gas, banded
  enum class Kind : uint8_t { Rock, Gas };

  // the old renderer's ranges: a rock a few hundred metres across to a giant; next door to far off
  static constexpr BackdropRange kRadiusKm{0.05, 5000.0};
  static constexpr BackdropRange kDistanceKm{1.0, 1.0e7};
  static constexpr BackdropRange kElevationDeg{-90.0, 90.0};
  /// Clear of the figures: no nearer than this many of its own radii
  static constexpr double kNearestRadii = 2.0;
  // a new one: a moon 150 km off, five times the size of ours in the sky (the old app's defaultBody)
  static constexpr double   kDefaultRadiusKm     = 3.5;
  static constexpr double   kDefaultDistanceKm   = 150.0;
  static constexpr double   kDefaultAzimuthDeg   = -60.0;
  static constexpr double   kDefaultElevationDeg = 30.0;
  static constexpr uint32_t kDefaultColor        = 0x9a958e;  ///< a grey of moon rock

  double radiusKm   = kDefaultRadiusKm;    ///< from its centre to its surface
  double distanceKm = kDefaultDistanceKm;  ///< from the figures to its centre
  double azimuthDeg = kDefaultAzimuthDeg;  ///< where the figures see it, as the sun's (from +Z toward +X), -180 to 180
  double elevationDeg = kDefaultElevationDeg;  ///< above their horizon; below it, it is on the planet's far side
  uint32_t color      = kDefaultColor;         ///< what it reflects, 8-bit sRGB 0xrrggbb (a file's "#rrggbb")
  Kind     kind       = Kind::Rock;

  /// Each value within its range, its azimuth taken round to -180 to 180 and its distance no nearer than
  /// kNearestRadii of its radius (the old renderer's)
  BackdropBody held() const;
  /// Toward its centre from the figures, unit length (as scene::Sun::direction)
  glm::dvec3 direction() const;
  /// How wide it stands in the figures' sky, degrees
  double acrossDeg() const;

  bool operator==(const BackdropBody&) const = default;
};

/// What stands round the scene out to the horizon (the old app's World tab, a scene file's `backdrop`
/// record, src/lib/options.ts BackdropOptions): nothing, land planted with the downloaded plants (a
/// meadow, a forest: the plants' to draw), or a small planet under the scene, grown from a seed or read
/// from a planet file, with other bodies in its sky. Its own ground takes the floor's place.
struct Backdrop {
  /// What it is (the file's `kind`)
  enum class Kind : uint8_t { None, Meadow, Forest, Planet };

  // the old renderer's ranges (fv_backdrop_state.cpp applyPatch; the app's BACKDROP_RANGES)
  static constexpr BackdropRange kSize{20.0, 200.0};   ///< metres across the thick grass
  static constexpr BackdropRange kDensity{0.25, 2.0};  ///< of every layer's own
  static constexpr BackdropRange kRelief{0.0, 2.0};    ///< 0 flat
  static constexpr BackdropRange kAir{1.0, 20.0};      ///< metres of air a metre of its land counts for
  static constexpr BackdropRange kWind{0.0, 100.0};    ///< km/h: still air to a gale's at the treetops
  static constexpr BackdropRange kRadiusKm{2.0, 100.0};  ///< a planet to walk round in an afternoon, to one whose horizon is half a kilometre off
  static constexpr BackdropRange kSea{0.0, 0.9};     ///< the share of a planet under water
  static constexpr BackdropRange kWaves{0.0, 1.0};   ///< a still sea to a swell
  static constexpr BackdropRange kPlaces{0.0, 2.0};  ///< what people left on it, 1 as their catalogue has it
  /// The seeds the renderer takes: Shuffle wraps round past the last
  static constexpr int kSeeds = 1 << 20;
  /// How many bodies a planet's sky holds (the frame's kWorldBodies)
  static constexpr size_t kMostBodies = 4;
  /// The longest planet file name: letters, digits, - and _, nothing of a path
  static constexpr size_t kMostPlanetName = 64;
  /// The ripples on a planet's sea against its waves (the old renderer's kSeaRipples): a breeze's under a
  /// swell at 1
  static constexpr double kSeaRipples = 0.6;

  // the old app's defaults (options.ts defaultBackdrop)
  static constexpr int    kDefaultSeed     = 1;
  static constexpr double kDefaultSize     = 60.0;
  static constexpr double kDefaultDensity  = 1.0;
  static constexpr double kDefaultRelief   = 1.0;
  static constexpr double kDefaultAir      = 6.0;
  static constexpr double kDefaultWind     = 0.0;
  static constexpr double kDefaultWindFrom = 90.0;
  static constexpr double kDefaultRadiusKm = 20.0;
  static constexpr double kDefaultSea      = 0.55;
  static constexpr double kDefaultWaves    = 0.5;
  static constexpr double kDefaultPlaces   = 1.0;

  Kind kind = Kind::None;
  int  seed = kDefaultSeed;  ///< which one: its land, and where everything stands, 0 to kSeeds
  double size = kDefaultSize;  ///< metres across the thick grass, round the scene and wherever the camera stands (the plants')
  double density = kDefaultDensity;  ///< how thickly it is planted, 1 as designed (the plants')
  double relief  = kDefaultRelief;   ///< how high the land stands: hills, and a planet's mountains in ranges; 0 flat
  /// How many metres of air each metre of its land counts for under the sky (the distance's haze, the
  /// physical sky's aerial perspective): 1 the air as it is
  double air    = kDefaultAir;
  bool   mature = false;  ///< grown firs among the near woods' young ones (the plants')
  /// The wind at the treetops, km/h, 0 still: the plants sway in it, and a planet's sea and lakes' waves
  /// travel in it (the view stays a moving one while they do); and where it blows from, degrees, an
  /// azimuth as the sun's
  double wind     = kDefaultWind;
  double windFrom = kDefaultWindFrom;
  double radiusKm = kDefaultRadiusKm;  ///< a planet's, to its sea: its horizon is nearer the smaller it is
  double sea      = kDefaultSea;       ///< the share of a planet's surface under the sea, 0 none
  double waves    = kDefaultWaves;     ///< how a planet's sea runs, 0 still to 1: its swell and the ripples on it
  double places   = kDefaultPlaces;    ///< what people left on a planet, 0 none (the places')
  /// Which planet it is, when it is one an author made: the id of a planet file (resources/planets'
  /// <id>.json), empty for a seed's own. Its seed, radius, sea and hills are then the file's.
  std::string               planet;
  std::vector<BackdropBody> bodies = {BackdropBody{}};  ///< the other bodies in a planet's sky, kMostBodies at most

  /// Each value within its range (the old app's readBackdrop): a seed whole, the bodies held and no more
  /// than kMostBodies, a planet's name dropped if it isn't one
  Backdrop held() const;
  /// Whether it is a small world under the scene (Kind::Planet)
  bool isPlanet() const { return kind == Kind::Planet; }

  bool operator==(const Backdrop&) const = default;
};

/// The next arrangement after `seed` (Shuffle): round to 0 past Backdrop::kSeeds
int nextBackdropSeed(int seed);
/// Whether `name` can be a planet file's id: 1 to Backdrop::kMostPlanetName letters, digits, - and _
bool isPlanetName(const std::string& name);
/// `degrees` taken round to -180 to 180 (the old renderer's wrapDegrees)
double wrapDegrees(double degrees);

}  // namespace fv::scene
