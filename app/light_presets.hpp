#pragma once

#include "engine/scene/surroundings.hpp"

#include <QString>

#include <span>

namespace fv::app {

/// A set-up of the light round the scene, of the old app's Light tab presets (src/lib/lightingPresets.ts)
/// that the renderer draws: the studio, the classic one-light portraits (the sun made as wide as a
/// softbox the key, the studio dimmed to a fill), a stylised night, and plain rooms for checking
/// materials. It sets the environment and the sun; the ground stays as it is.
struct LightPreset {
  QString            label;
  QString            tip;  ///< what it shows
  scene::Environment environment;
  scene::Sun         sun;

  /// `surroundings` lit as this preset lights them, on their own ground
  scene::Surroundings on(scene::Surroundings surroundings) const;
  /// Whether `surroundings` are lit as this preset lights them, whatever their ground
  bool lights(const scene::Surroundings& surroundings) const;
};

/// The presets, in the order the Light tab shows them: the studio's first, then the night's, then the
/// checks'
std::span<const LightPreset> lightPresets();

}  // namespace fv::app
