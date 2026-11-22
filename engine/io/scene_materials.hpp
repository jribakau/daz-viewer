#pragma once

#include "engine/io/scene_file.hpp"

#include <json.hpp>  // nlohmann's, private to fv_io: this header is scene_file.cpp's alone

#include <string>
#include <vector>

/// A scene file's material edits and a DAZ figure's presets chosen, read from a prop's record and written
/// over it (scene_file.cpp's helpers): as the old app wrote them, `figure.materials` or `model.materials`,
/// {"<key>": {"edits": {"<value>": ...}}} as its `material.set` took them (a colour "#rrggbb", sRGB), and a
/// figure's materialPresets, skin, eyes, makeup, materialPresetsOver, tattoos and shaders
namespace fv::io::materials {

using Json = nlohmann::ordered_json;

/// The material edits and presets of a prop's `record` into `prop` (a DAZ figure's from its `figure`, a
/// model's from its `model`); a value it can't take is a line of `notes`, and left out
void read(const Json& record, SceneProp& prop, std::vector<std::string>& notes);

/// Writes `prop`'s material edits and presets over its `record`, each part only where it differs from
/// what the record holds: an edit this app doesn't know stays, one taken off goes, and a material left
/// with no edits goes from the list
void write(const SceneProp& prop, Json& record);

}  // namespace fv::io::materials
