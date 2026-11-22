#pragma once

#include <cstdint>
#include <optional>

namespace fv::scene {

/// The season the physical sky's clock puts the sun's arc in (the old app's sunPath.ts): the sun's
/// declination at the summer solstice, an equinox and the winter solstice
enum class Season : uint8_t { Summer, Equinox, Winter };

/// The physical sky's clouds, in three tiers over one another as cloud cover is reported (the old app's
/// cloud* keys, the old renderer's sky_clouds): the low tier's share of the land it shades (0 clear, 1
/// overcast), its kind and depth; the mid tier's altocumulus and the high tier's cirrus, each its own
/// cover (cirrus: the share of the sky it veils); which arrangement of them all; and the wind they drift on.
struct Clouds {
  /// The low tier's kinds (the old renderer's CLOUD_TYPE_* below CLOUD_LOW_TYPE_COUNT)
  enum class Kind : uint8_t { Cumulus, Stratocumulus, Stratus };
  // each kind's depth from base to tops as it is put on, km (the old app's CLOUD_TYPE_THICKNESS)
  static constexpr float kCumulusKm       = 1.45f;  ///< fair-weather heaps
  static constexpr float kStratocumulusKm = 0.6f;   ///< a low deck of lumps and rolls
  static constexpr float kStratusKm       = 0.4f;   ///< a flat grey sheet
  // the Thickness slider's range, km (the old app's): a thin sheet to a towering cumulus
  static constexpr float kThinnestKm = 0.2f;
  static constexpr float kThickestKm = 4.0f;
  /// The fastest wind the clouds drift on, km/h (the old renderer's limit): a gale's at their height
  static constexpr float kFastestDriftKmh = 300.0f;
  /// Where the wind blows from, an azimuth as the sun's (the old app's default: from the figure's left)
  static constexpr float kDefaultDriftFromDeg = 90.0f;

  float    coverage     = 0.0f;        ///< the low tier: 0 clear to 1 overcast
  float    thicknessKm  = kCumulusKm;  ///< the low tier's depth, base to the highest tops
  Kind     kind         = Kind::Cumulus;
  float    mid          = 0.0f;  ///< altocumulus, 3 km up: the share of the land they shade
  float    high         = 0.0f;  ///< cirrus, 7.5 km up: the share of the sky they veil
  uint32_t seed         = 0;     ///< which arrangement of them
  float    driftKmh     = 0.0f;  ///< the wind that carries them over the land; 0 they hold still
  float    driftFromDeg = kDefaultDriftFromDeg;

  /// Whether any tier has clouds
  bool any() const { return coverage > 0.0f || mid > 0.0f || high > 0.0f; }
  /// A kind's depth as it is put on (the Type choice sets the thickness to it)
  static float thicknessOf(Kind kind);

  bool operator==(const Clouds&) const = default;
};

/// What the physical sky (Environment::Source::Sky) is made of beside the sun (the old app's Light tab's
/// Sky and Sun sections): how far one sees through its air, the clock the sun's height is read as, the
/// moon and the night sky, whether the exposure follows its light, and its clouds. Kept while another
/// environment lights the scene, for the sky to come back to.
struct Sky {
  /// The atmosphere's own air: about 49 km, a clear day (skyVisibility 0)
  static constexpr float kOwnVisibilityKm = 49.0f;
  /// The Air slider's range, km (the old app's SKY_HAZIEST, SKY_CLEAREST): a fog to air clearer than a
  /// clear day; the renderer's lighting takes no less
  static constexpr float kHaziestKm  = 1.0f;
  static constexpr float kClearestKm = 200.0f;
  static constexpr float kFullMoon   = 0.5f;  ///< a phase: 0 new, 0.25 first quarter, 0.5 full, 0.75 last quarter

  /// How far one sees through the air, km: a dark object that far keeps 2% of its contrast (the old
  /// renderer's sky_visibility); 0 is the atmosphere as it is. Hazier air whitens the horizon, widens
  /// the glow round the sun and dims it, all as one.
  float visibilityKm = 0.0f;
  /// The clock: the sun-time hour the sun's elevation comes at (12 noon, the sun at its highest), none
  /// while it never does in the season (the sun placed by hand higher or lower than it gets)
  std::optional<float> hour;
  Season               season = Season::Summer;
  /// The moon where the clock and its phase put it: drawn with its phase, and at night, once its light
  /// beats the twilight's, the light of the scene
  bool  moon      = true;
  float moonPhase = kFullMoon;
  /// The stars where they stand at this hour, the Milky Way and the air's own glow
  bool night = true;
  /// The exposure opens up as the light goes (the sun going down, or off), and the exposure slider is
  /// set on top of that (the camera's metering, the old app's exposureFollowsSun)
  bool   exposureFollowsSun = true;
  Clouds clouds;

  bool operator==(const Sky&) const = default;
};

}  // namespace fv::scene
