#pragma once

#include "engine/scene/surroundings.hpp"

#include <QByteArray>
#include <QString>

#include <filesystem>
#include <optional>
#include <vector>

namespace fv::app {

/// A set-up of the light round the scene, of the old app's Light tab presets (src/lib/lightingPresets.ts):
/// the physical sky at the day's stops (clear, under broken cloud, in open shade), the studio, a photo
/// studio's and an overcast sky's HDRIs, the classic one-light portraits (the sun made as wide as a softbox
/// the key, the studio dimmed to a fill), a stylised night, and plain rooms for checking materials. It sets
/// the environment, the sun and the physical sky's own (the old app's whole Light tab, but whether the
/// exposure follows the sky, which is the camera's); the ground and the light mix stay as they are, and so
/// does an image loaded, for a preset with none.
struct LightPreset {
  QString            label;
  QString            group;  ///< what the Light tab shows it under: Outdoor, Studio or Checks (the old app's)
  QString            tip;    ///< what it shows
  scene::Environment environment;
  scene::Sun         sun;
  scene::Sky         sky;  ///< the physical sky's own: a day's clock and clouds, or as the light starts
  /// One of the app's own: its HDRI is matched by its file's name, wherever it lies (a saved one's by its
  /// path)
  bool builtIn = false;

  /// `surroundings` lit as this preset lights them, on their own ground, through their own mix
  scene::Surroundings on(scene::Surroundings surroundings) const;
  /// Whether `surroundings` are lit as this preset lights them, judged on what shows (the old app's
  /// lookMatches): each number within a float's saving of it, and not what doesn't show (a sun's colour,
  /// size and place when it is off, a background colour not in use, the turn of a plain colour, of none or
  /// of the physical sky; under that sky its season, air and clouds, the sun's place whether it is on or
  /// not, but not its colour and size, which the sky sets), whatever their ground and mix
  bool lights(const scene::Surroundings& surroundings) const;
};

/// The presets, in the order the Light tab shows them, by group: Outdoor, Studio, Checks. Those of an
/// HDRI are offered when it is in `images` (the samples' HDRIs).
std::vector<LightPreset> lightPresets(const std::filesystem::path& images);

/// The samples' HDRIs (samples/hdri) where they are from `from` (the app's folder) or a folder above
/// it, as they are from a build in the repository; empty when there are none
std::filesystem::path findSampleImages(const std::filesystem::path& from);

/// The HDR images (.hdr in any case; an OpenEXR isn't read yet) in `samples` and up to three folders
/// below it, by path (the old app's discoverSamples): what the Light tab's Samples picker offers
std::vector<std::filesystem::path> sampleImagesIn(const std::filesystem::path& samples);

/// A set-up of the user's own, saved from the Light tab (the old app's saved light presets): its name and
/// the environment and sun it puts on, an HDR image by its path
struct SavedLightPreset {
  QString            name;
  scene::Environment environment;
  scene::Sun         sun;
  scene::Sky         sky;  ///< the physical sky's own, as it was saved

  /// As a preset the Light tab puts on
  LightPreset preset() const { return {.label = name, .environment = environment, .sun = sun, .sky = sky}; }
  bool        operator==(const SavedLightPreset&) const = default;
};

/// The user's set-ups as the settings keep them (JSON, a list of {name, environment, sun, sky}); what can't
/// be read of it is left out
std::vector<SavedLightPreset> readSavedPresets(const QByteArray& kept);
/// `presets` as the settings keep them
QByteArray writeSavedPresets(const std::vector<SavedLightPreset>& presets);
/// `presets` with `saved` among them: in place of one of its name in any case, else after them
std::vector<SavedLightPreset> withSaved(std::vector<SavedLightPreset> presets, SavedLightPreset saved);

}  // namespace fv::app
