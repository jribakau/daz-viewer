#pragma once

#include "engine/io/scene_file.hpp"

#include <json.hpp>  // nlohmann's, private to fv_io: this header is scene_file.cpp's alone

#include <optional>

namespace fv::io::weather {

using Json = nlohmann::ordered_json;

/// The weather's keys of a file's `lighting` (the old app's LightingState): the haze (`hazeEnabled`,
/// `hazeVisibility`, `hazeGlow`, `hazeHeight`, `hazePatches`) and the rain (`rainEnabled`, `rainRate`,
/// `rainWind`, `rainFalling`). As the old app opened one: a file from before the haze has clear air; the
/// rain is what the file says of it, the rest as it was (the old app's open left the rain alone).
void read(const Json& lighting, Changes<scene::Surroundings>& changes);

/// The ground's water among a file's `raster` (the old app's RasterOptions): the floor's `groundWater`,
/// the water's `groundRipples`, `groundDepth` and `groundWaves`. A file from before them has a dry floor
/// and the water's defaults, as the old app opened it; one whose raster names no ground it knows, nothing.
void readGround(const Json& raster, Changes<scene::Surroundings>& changes);

/// The weather's keys into the file's `lighting` and the ground's water into its `raster`, each that isn't
/// as `was` has it (every one without a `was`), as the old app wrote them
void write(const scene::Surroundings& now, const scene::Surroundings* was, Json& file);

/// A DAZ figure's rain on its skin (its record's `figure.rain`: `on`, `amount`, `time`, `dried`, `seed`),
/// as the old app read it: none without its switch; a value that isn't a number its default, a seed that
/// isn't a whole number of 0 or more its default; then held to its ranges
std::optional<scene::SkinRain> readSkinRain(const Json& figure);

/// `prop`'s rain on its skin into its record's `figure.rain` where it says to write it
/// (SceneProp::writesRain), every key of it, what else the record's has kept; none takes the record's out
void writeSkinRain(const SceneProp& prop, Json& record);

}  // namespace fv::io::weather
