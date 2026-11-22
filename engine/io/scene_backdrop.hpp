#pragma once

#include "engine/scene/backdrop.hpp"

#include <json.hpp>  // nlohmann's, private to fv_io: this header is scene_file.cpp's alone

/// A scene file's `backdrop` record as the old app wrote and read it (src/lib/native/backdrop.ts,
/// sceneFile.ts): {kind, seed, size, density, relief, air, mature, wind, windFrom, radius, sea, waves,
/// places, planet, bodies: [{radius, distance, azimuth, elevation, color, kind}]}. A file from before it
/// was a record of its own has it among `raster` as `backdrop`, `backdropSeed` and so on.
namespace fv::io::backdrop {

using Json = nlohmann::ordered_json;

/// The record's keys among `raster` before it was its own (the old app's RASTER_KEYS), in its fields' order
inline constexpr const char* kRasterKeys[] = {"backdrop",         "backdropSeed",   "backdropSize",   "backdropDensity",
                                              "backdropRelief",   "backdropAir",    "backdropMature", "backdropWind",
                                              "backdropWindFrom", "backdropRadius", "backdropSea",    "backdropWaves",
                                              "backdropPlaces",   "backdropPlanet", "backdropBodies"};

/// The backdrop `file` gives (its `backdrop`, else what its `raster` holds of one), each value within
/// its range and what it leaves out or doesn't give as one the default's (the old app's readBackdrop):
/// a file with none has the default, nothing round the scene
scene::Backdrop read(const Json& file);

/// `now` into the file's `backdrop`, each value that isn't as `was` has it (all of them without a `was`,
/// or into a file with no record of its own, whole as the old app wrote one), what this app doesn't
/// read of the record kept; a body changed writes the bodies whole. A record written leaves `raster`
/// none of the keys it was kept under once (the old app's withoutBackdrop).
void write(const scene::Backdrop& now, const scene::Backdrop* was, Json& file);

}  // namespace fv::io::backdrop
