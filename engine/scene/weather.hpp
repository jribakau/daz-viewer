#pragma once

#include <cstdint>

namespace fv::scene {

/// A thin haze in the air round the scene, lit by every light of it whatever the environment (the old
/// app's Light tab › Haze, its renderer's haze.h.slang): beams from spotlights, halos round lamps, a far
/// wall veiled. It lies between the eye and what the eye sees; what a mirror or a window shows isn't hazed
/// again, and light on its way to a surface isn't dimmed by it. Thickest at the floor, thinning over its
/// height, in soft patches. A light preset leaves it as it is: it is the scene's air.
struct Haze {
  // the Visibility slider's ends, metres (the old app's HAZE_NEAREST, HAZE_FARTHEST): a smoky room to a
  // city's evening air
  static constexpr float kNearestM  = 5.0f;
  static constexpr float kFarthestM = 2000.0f;
  // what a scene file's visibility is read within, metres (the old renderer's): a fog you can touch to a
  // clear day's air
  static constexpr float kLeastM = 1.0f;
  static constexpr float kMostM  = 1e5f;
  /// The most glow there is (the old renderer's): past it, the haze's phase function is a spike no light
  /// sample finds
  static constexpr float kMostGlow = 0.9f;
  // the Height slider's ends, metres (HAZE_LOWEST, HAZE_HIGHEST): a stage's low fog to a valley's mist;
  // past its end the haze is even through the height
  static constexpr float kLowestM  = 0.2f;
  static constexpr float kHighestM = 50.0f;
  /// The most a scene file's height is read as, metres (the old renderer's)
  static constexpr float kMostHeightM = 1000.0f;
  // the old app's defaults (options.ts, defaultLighting)
  static constexpr float kDefaultVisibilityM = 100.0f;  ///< beams in a room, its far wall veiled
  static constexpr float kDefaultGlow        = 0.7f;

  bool on = false;
  /// How far one sees through it at the floor, metres: a dark object that far keeps 2% of its contrast
  /// (Koschmieder's)
  float visibilityM = kDefaultVisibilityM;
  /// How much it sends light on rather than aside: Henyey and Greenstein's g, 0 every way alike
  float glow = kDefaultGlow;
  /// The height over the floor it thins to a third over, metres; 0: even through the height
  float heightM = 0.0f;
  /// How uneven it is: 0 even, 1 patches from none to twice the density
  float patches = 0.0f;

  bool operator==(const Haze&) const = default;
};

/// Rain falling in the air round the camera (the old app's Light tab › Rain, its renderer's rain pass):
/// drops as many and as big as the rate gives (Marshall and Palmer's), falling at their own speeds,
/// slanted by the wind (from where the clouds' wind blows from), each drawn as the streak its fall makes
/// while the shutter is open. None falls under a roof or a tree, and what they reach gets wet. A light
/// preset leaves it as it is: it is the scene's weather.
struct Rain {
  // the Rate slider's ends, mm/h (the old app's RAIN_LIGHTEST, RAIN_HARDEST): a drizzle's least to a
  // cloudburst's
  static constexpr float kLightestMmH = 0.5f;
  static constexpr float kHardestMmH  = 100.0f;
  /// The hardest a scene file's rate is read as, mm/h (the old renderer's)
  static constexpr float kMostMmH = 300.0f;
  /// The Wind slider's end, m/s (the old app's)
  static constexpr float kWindiestMs = 20.0f;
  /// The most a scene file's wind is read as, m/s (the old renderer's)
  static constexpr float kMostWindMs = 40.0f;
  /// The shutter a drop's streak is its fall over, seconds, where the camera has none of its own (the
  /// simple exposure): video's (the old app's RAIN_SHUTTER)
  static constexpr float kShutterS = 1.0f / 60.0f;
  // the old app's defaults (options.ts, defaultLighting)
  static constexpr float kDefaultRateMmH = 5.0f;  ///< moderate rain
  static constexpr float kDefaultWindMs  = 2.0f;

  bool  on      = false;
  float rateMmH = kDefaultRateMmH;  ///< how hard it rains: 1 a drizzle, 2.5 light, 7.5 heavy, 50 a downpour
  float windMs  = kDefaultWindMs;   ///< the wind at the ground, which slants the drops
  bool  falling = true;             ///< the drops fall; off, they hold where they are, as in a photograph

  /// The rate that falls: none while it is off
  float rate() const { return on ? rateMmH : 0.0f; }

  bool operator==(const Rain&) const = default;
};

/// Rain on a figure's skin (a scene file's `figure.rain`, the old app's Physics › Rain): drops land where
/// the rain reaches the body, merge into beads, and those too heavy for their slope run down the way
/// gravity pulls in the pose, leaving a wet track; what hangs under a chin or a fingertip drips off; once
/// the rain stops it dries. Seeded: the same body, pose, settings and seed land the same drops.
struct SkinRain {
  // the ranges it is held to (the old renderer's clamped): a drizzle to a downpour, rained a second to two
  // minutes, dried up to five
  static constexpr float kLeastAmount = 0.05f;
  static constexpr float kMostAmount  = 1.0f;
  static constexpr float kLeastTimeS  = 1.0f;
  static constexpr float kMostTimeS   = 120.0f;
  static constexpr float kMostDriedS  = 300.0f;
  // the old renderer's defaults
  static constexpr float kDefaultAmount = 0.6f;
  static constexpr float kDefaultTimeS  = 30.0f;

  bool     on     = false;
  float    amount = kDefaultAmount;  ///< how hard it rains: 0.05 a drizzle, 1 a downpour
  float    timeS  = kDefaultTimeS;   ///< how long it rained
  float    driedS = 0.0f;            ///< how long since it stopped
  uint32_t seed   = 1;               ///< another seed lands other drops

  /// The same, each value within its range (a value that isn't a number its default)
  SkinRain clamped() const;

  bool operator==(const SkinRain&) const = default;
};

}  // namespace fv::scene
