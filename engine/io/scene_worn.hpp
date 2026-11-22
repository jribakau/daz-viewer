#pragma once

#include "engine/io/scene_file.hpp"

#include <json.hpp>  // nlohmann's, private to fv_io: this header is scene_file.cpp's alone

/// What a DAZ figure wears in a scene file, read from a prop's record and written over it (scene_file.cpp's
/// helpers): its `figure.worn`, as the old app wrote it, an entry an item: {rel, visible, label, id, key,
/// cloth?, tight?, keepFull?, fit?, color?}
namespace fv::io::worn {

using Json = nlohmann::ordered_json;

/// The worn items of a DAZ figure's `record` into `prop`, shown or not; one that names no file is left out
void read(const Json& record, SceneProp& prop);

/// Writes `prop`'s worn items over its `record`'s, where it says to (SceneProp::writesWorn): each over the
/// entry of its key, else of its file and label, so what this app doesn't read of one stays (its dForce
/// cloth, how skin tight it was made, its fit); an entry of an item it wears no longer goes
void write(const SceneProp& prop, Json& record);

}  // namespace fv::io::worn
