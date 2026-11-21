#pragma once

#include "engine/daz/dson.hpp"
#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <expected>
#include <span>
#include <string>

namespace fv::daz {

/// The exposure DAZ's photometric light is taken at (the old renderer's): EV 13 at ISO 100, a bright
/// overcast day's
inline constexpr int    kIrayExposureValue = 13;
inline constexpr double kIrayIso           = 100.0;
/// A reflected-light meter's calibration (ISO 2720's K, cd/m2 s): it puts mid grey at a luminance of
/// K x 2^EV / ISO
inline constexpr double kMeterCalibration = 12.5;
/// The mid grey a meter exposes for, its reflectance
inline constexpr double kMidGrey = 0.18;
/// What a photometric value is in the scene's light, a luminance (cd/m2) its radiance, an intensity
/// (cd) or an illuminance (lux) likewise: mid grey's luminance at kIrayExposureValue is the scene's
/// 0.18 (the old renderer's emissionStrength)
inline constexpr double kScenePerNit = kMidGrey * kIrayIso / (kMeterCalibration * double(1u << kIrayExposureValue));

/// Iray's colour of a blackbody at `kelvin` (MDL's math::blackbody: the MDL SDK's fit of a Planck
/// spectrum under the CIE 1931 observer, in linear Rec. 709), its luminance 1; white below 1 K, where
/// Iray takes the colour alone. 6500 K comes out a touch magenta, as in Iray.
[[nodiscard]] glm::vec3 blackbody(float kelvin);

/// A DAZ light as the renderer has one, from its node_library entry and then the scene's node over it
/// (`sources`, each's channels over the last's): a point, a spot or a distant light, its flux (lumens,
/// times its Intensity; a distant light's illuminance) in the scene's light (kScenePerNit), its colour
/// its Color times its Temperature's blackbody, a point's or a spot's size its Shadow Softness. An Iray
/// area light is a sized one: a rectangle or a disc, one-sided, a spot across a quarter turn as bright
/// ahead as it is (Lambert's), two-sided a point as bright as each side; a sphere or a cylinder, a
/// sphere of its width.
/// @return it; or why it isn't drawn: it is off, or isn't photometric (3Delight's)
[[nodiscard]] std::expected<scene::Light, std::string> readLight(std::span<const Element> sources);

}  // namespace fv::daz
