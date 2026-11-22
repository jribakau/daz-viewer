#pragma once

#include "engine/daz/dson.hpp"
#include "engine/scene/photometry.hpp"
#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <expected>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace fv::daz {

// the photometric exposure DAZ's light is taken at (scene/photometry.hpp)
using scene::kIrayExposureValue;
using scene::kIrayIso;
using scene::kMeterCalibration;
using scene::kMidGrey;
using scene::kScenePerNit;

/// Iray's colour of a blackbody at `kelvin` (MDL's math::blackbody: the MDL SDK's fit of a Planck
/// spectrum under the CIE 1931 observer, in linear Rec. 709), its luminance 1; white below 1 K, where
/// Iray takes the colour alone. 6500 K comes out a touch magenta, as in Iray.
[[nodiscard]] glm::vec3 blackbody(float kelvin);

/// Reads the photometric web at a library path (UTF-8, as a Light Profile channel names it, its
/// leading slash gone): the profile, or none where it can't be read
using LightProfileReader = std::function<std::shared_ptr<const scene::LightProfile>(std::string_view file)>;

/// A DAZ light as the renderer has one, from its node_library entry and then the scene's node over it
/// (`sources`, each's channels over the last's): a point, a spot or a distant light, its flux (lumens,
/// times its Intensity; a distant light's illuminance) in the scene's light (kScenePerNit), its colour
/// its Color times its Temperature's blackbody, a point's or a spot's size its Shadow Softness. An Iray
/// area light is a sized one: a rectangle or a disc, one-sided, a spot across a quarter turn as bright
/// ahead as it is (Lambert's), two-sided a point as bright as each side; a sphere or a cylinder, a
/// sphere of its width. A point light's Light Profile (an IES file, read by `profiles`) shapes it, its
/// flux as Iray spreads it, over the profile's solid angle (scene::LightProfile::solidAngle).
/// @return it; or why it isn't drawn: it is off, or isn't photometric (3Delight's)
[[nodiscard]] std::expected<scene::Light, std::string> readLight(std::span<const Element>  sources,
                                                                 const LightProfileReader& profiles = {});

}  // namespace fv::daz
