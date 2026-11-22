#pragma once

#include "engine/io/scene_file.hpp"

#include <json.hpp>  // nlohmann's, private to fv_io: this header is scene_file.cpp's alone

namespace fv::io::sky {

using Json = nlohmann::ordered_json;

/// The physical sky's keys of a file's `lighting` (the old app's LightingState, as its scene open read
/// them): the air (`skyVisibility`), the clock (`sunTime`, `sunSeason`), the moon (`moonEnabled`,
/// `moonPhase`), the night sky (`nightSky`), `exposureFollowsSun`, and the clouds (`cloudCoverage`,
/// `cloudThickness`, `cloudType`, `cloudMidCoverage`, `cloudHighCoverage`, `cloudSeed`, `cloudDrift`,
/// `cloudDriftFrom`). As the old app opened one: a file from before the clouds has a clear sky, from before
/// the sky's visibility the atmosphere's own air, from before the sky's clock an exposure that doesn't
/// follow the sun, and one of a single tier its altocumulus the mid tier's now; then the clock follows the
/// sun's elevation (scene::followElevation). What else a file doesn't give stays as it was.
void read(const Json& lighting, Changes<scene::Surroundings>& changes);

/// The physical sky's keys into the file's `lighting`, each that isn't as `was` has it (every one without a
/// `was`), as the old app wrote them
void write(const scene::Sky& now, const scene::Sky* was, Json& file);

}  // namespace fv::io::sky
