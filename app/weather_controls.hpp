#pragma once

#include "app/controls.hpp"
#include "app/sky_controls.hpp"

#include <QString>

class QFormLayout;
class QVBoxLayout;

namespace fv::app {

/// The Ground section's rows (the old app's Light tab › Background and ground): what is under the figures (a
/// floor, the floor under a body of water, the shadows alone over the background, or nothing), and the
/// water: a floor's Wet and its Ripples once it has puddles; the water's Depth, Waves and Ripples. Added at
/// the top of the section; `floorShown` says the floor's own rows (its colour, roughness, fade) apply.
void addGroundRows(Controls& controls, QFormLayout* form, SurroundingsNow now, EditSurroundings edit);

/// Whether the ground is a floor seen (a floor, or one under water): its colour, roughness and fade apply
bool floorShown(const scene::Surroundings& surroundings);

/// The Light tab's Haze and Rain sections (the old app's): the haze in the air (its visibility on a log
/// track, its glow, how it thins with height and how patchy it is) and the rain (its rate on a log track and
/// its stops, the wind that slants it, whether it falls), each shown while it is on. A light preset leaves
/// both as they are: they are the scene's weather.
void addWeatherSections(Controls& controls, QVBoxLayout* column, SurroundingsNow now, EditSurroundings edit);

}  // namespace fv::app
