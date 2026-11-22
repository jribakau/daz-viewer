#pragma once

#include "engine/io/scene_file.hpp"

#include <json.hpp>  // nlohmann's, private to fv_io: this header is scene_file.cpp's alone

/// A light prop's and a camera prop's records as the old app wrote them (scene_file.cpp's helpers): a
/// light's `light` {type, color, intensity, radius, inner, outer, litMode, litProps, shadowMode,
/// shadowProps, group} and a camera's `camera` {focalLength, dof, fStop, focusMode, focusDistance,
/// blades, bladeRotation, flash, locked, targetDistance}; and the light mix, `lighting.mix`
/// {sky, sun, glow, lamps, lamps2, lamps3: {on, stops, tint}}
namespace fv::io::props {

using Json = nlohmann::ordered_json;

/// How far ahead of a camera prop that doesn't say the point it orbits is, metres: a figure across a
/// room (the app's fixed focus)
inline constexpr float kDefaultCameraTarget = 3.0f;

/// A lens's depth of field as a file gives it (the app's CameraLens: a view's or a camera's): a number in
/// range changes it, anything else leaves it
void readLens(const Json& lens, scene::Lens& to);
/// A light prop's `light` as the app wrote it (its PropLight): what it doesn't give stays as
/// scene::Light has it, a directional light's size from its radius as the old renderer read it
/// (scene::Light::directionalSize)
scene::Light lightOf(const Json* light);
/// A light prop's `light`'s group in the light mix: 0 to 2, 0 for anything else
uint8_t groupOf(const Json* light);
/// A camera prop's `camera` as the app wrote it (its PropCamera): its lens, target distance and lock;
/// what it doesn't give stays as SceneProp::Camera has it, the target kDefaultCameraTarget ahead
SceneProp::Camera cameraOf(const Json* camera);

/// Writes `prop`'s light or camera over its `record`'s, each field only where it differs from what the
/// record reads as, so what this app doesn't read stays (a light's linking, a camera's flash); a record
/// without one gets it whole, as the old app wrote one
void write(const SceneProp& prop, Json& record);

/// The light mix a scene file's `lighting` gives, a group's level at a time: what it doesn't give (a
/// group, or a value that isn't one) stays as it was
void readMix(const Json& lighting, Changes<scene::Surroundings>& changes);

/// The light mix into the file's `lighting.mix`, whole, where it isn't as it was (`was`; every time
/// without one)
void writeMix(const scene::LightMix& mix, const scene::LightMix* was, Json& file);

}  // namespace fv::io::props
