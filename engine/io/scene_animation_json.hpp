#pragma once

#include "engine/io/scene_animation.hpp"

#include <json.hpp>  // nlohmann's, private to fv_io: this header is scene_file.cpp's alone

#include <string>
#include <vector>

/// A scene file's animation, read from a prop's record and the file and written over them (scene_file.cpp's
/// helpers): a DAZ figure's `figure.animation` as the old app wrote and read it, and this app's own, which
/// the old app reads past: a model's `model.clip`, a prop's `keys`, and the file's `animation`
namespace fv::io::animation {

using Json = nlohmann::ordered_json;

/// A prop's animation from its `record` into `prop` (none when it has none); what can't be read is a line
/// of `notes`, and left out
void read(const Json& record, SceneProp& prop, std::vector<std::string>& notes);
/// Writes `prop`'s animation over its `record`: each part where it has it, taken off where it hasn't
void write(const SceneProp& prop, Json& record);

/// A transform as a scene file keeps a prop's (`{t, r, e, s}`; scene_file.cpp's, which defines these):
/// its rotation's angles where they are its quaternion's. A placement key keeps its placement so.
scene::Transform transformIn(const Json& object);
/// `transform` written into `object` as a scene file keeps a prop's
void writeTransformIn(const scene::Transform& transform, Json& object);

/// The file's timeline into `out` (none when it has none)
void readPlayback(const Json& file, SceneFile& out);
/// Writes `playback` over the file's; none leaves the file's as it is
void writePlayback(const ScenePlayback* playback, Json& file);

}  // namespace fv::io::animation
