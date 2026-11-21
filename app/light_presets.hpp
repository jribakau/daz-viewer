#pragma once

#include "engine/scene/surroundings.hpp"

#include <QString>

#include <filesystem>
#include <vector>

namespace fv::app {

/// A set-up of the light round the scene, of the old app's Light tab presets (src/lib/lightingPresets.ts)
/// that the renderer draws: the studio, a photo studio's and an overcast sky's HDRIs, the classic
/// one-light portraits (the sun made as wide as a softbox the key, the studio dimmed to a fill), a
/// stylised night, and plain rooms for checking materials. It sets the environment and the sun; the
/// ground stays as it is, and so does an image loaded, for a preset with none.
struct LightPreset {
  QString            label;
  QString            tip;  ///< what it shows
  scene::Environment environment;
  scene::Sun         sun;

  /// `surroundings` lit as this preset lights them, on their own ground
  scene::Surroundings on(scene::Surroundings surroundings) const;
  /// Whether `surroundings` are lit as this preset lights them, whatever their ground
  bool lights(const scene::Surroundings& surroundings) const { return on(surroundings) == surroundings; }
};

/// The presets, in the order the Light tab shows them: the studios first, the portraits, the night and
/// the checks. Those of an HDRI are offered when it is in `images` (the samples' HDRIs).
std::vector<LightPreset> lightPresets(const std::filesystem::path& images);

/// The samples' HDRIs (samples/hdri) where they are from `from` (the app's folder) or a folder above
/// it, as they are from a build in the repository; empty when there are none
std::filesystem::path findSampleImages(const std::filesystem::path& from);

}  // namespace fv::app
