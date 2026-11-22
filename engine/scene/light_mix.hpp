#pragma once

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace fv::scene {

/// One group's level in the light mix: on or off, brighter or dimmer by stops, tinted
struct MixLevel {
  /// The most stops either way a file's level is taken at (the old app's completeMix): 256 times the
  /// light or a 256th of it, past anything the Light tab's slider reaches
  static constexpr float kMostStops = 8.0f;

  bool      on    = true;
  float     stops = 0.0f;             ///< each twice the light (+) or half (-)
  glm::vec3 tint  = glm::vec3(1.0f);  ///< linear: what the group's light is multiplied by

  /// What the group's light is multiplied by, channel by channel: 0 off
  glm::vec3 gain() const;
  /// Whether it leaves its group's light as it is
  bool neutral() const { return on && stops == 0.0f && tint == glm::vec3(1.0f); }

  bool operator==(const MixLevel&) const = default;
};

/// The light mix (the old app's Light tab › Light mix, lightMix.ts): each light of the scene is in one
/// group, and each group's light is switched, made brighter or dimmer and tinted as a whole. The
/// environment is the sky's, the sun the sun's, what surfaces give off the glow's, and the lights a
/// scene places the lamps' (a light prop in the lamp group it names, the rest in the first).
struct LightMix {
  /// Its groups, in the old renderer's order (shaderio LIGHT_GROUP_*)
  enum class Group : uint8_t { Sky, Sun, Glow, Lamps, Lamps2, Lamps3 };
  static constexpr size_t kGroups     = 6;  ///< how many groups there are, Group's
  static constexpr size_t kLampGroups = 3;  ///< Lamps, Lamps2 and Lamps3: a light prop's `group` 0 to 2
  /// Each group's name in a scene file's `lighting.mix`, in Group's order
  static constexpr std::array<std::string_view, kGroups> kNames = {"sky", "sun", "glow", "lamps", "lamps2", "lamps3"};

  std::array<MixLevel, kGroups> levels;  ///< each group's, in Group's order

  const MixLevel& operator[](Group group) const { return levels[size_t(group)]; }
  MixLevel&       operator[](Group group) { return levels[size_t(group)]; }
  /// The level of lamp group `lamp` (0 to 2; past them, the first)
  const MixLevel& lamp(uint32_t lamp) const { return levels[size_t(Group::Lamps) + (lamp < kLampGroups ? lamp : 0)]; }
  /// Whether it leaves every group as it is lit
  bool neutral() const;
  /// Whether `other` gives what surfaces give off and the lamps the same light (what flattening a scene
  /// takes in; the sky and the sun are the renderer's)
  bool sameInScene(const LightMix& other) const;

  bool operator==(const LightMix&) const = default;
};

/// The coldest and hottest light a temperature is taken at, kelvin (the old app's kelvinToHex)
inline constexpr float kLeastKelvin = 1000.0f;
inline constexpr float kMostKelvin  = 40000.0f;

/// The colour of a light at `kelvin` (a black body's, Tanner Helland's fit: the old app's kelvinToHex),
/// as 8-bit sRGB in 0xrrggbb, the temperature taken within kLeastKelvin to kMostKelvin
uint32_t kelvinSrgb(float kelvin);

}  // namespace fv::scene
