#pragma once

#include "engine/render/shaders/mid_grey.h"

namespace fv::scene {

/// The exposure DAZ's photometric light is taken at (the old renderer's): EV 13 at ISO 100, a bright
/// overcast day's
inline constexpr int    kIrayExposureValue = 13;
inline constexpr double kIrayIso           = 100.0;
/// A reflected-light meter's calibration (ISO 2720's K, cd/m2 s): it puts mid grey at a luminance of
/// K x 2^EV / ISO
inline constexpr double kMeterCalibration = 12.5;
/// The mid grey a meter exposes for, its reflectance: the shaders' too (shaders/mid_grey.h)
inline constexpr double kMidGrey = FV_MID_GREY;
/// What a photometric value is in the scene's light, a luminance (cd/m2) its radiance, an intensity
/// (cd) or an illuminance (lux) likewise: mid grey's luminance at kIrayExposureValue is the scene's
/// 0.18 (the old renderer's emissionStrength). The pixel readout's cd/m2 are the scene's light over it.
inline constexpr double kScenePerNit = kMidGrey * kIrayIso / (kMeterCalibration * double(1u << kIrayExposureValue));

}  // namespace fv::scene
