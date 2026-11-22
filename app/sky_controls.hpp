#pragma once

#include "app/controls.hpp"
#include "engine/scene/sky_light.hpp"
#include "engine/scene/surroundings.hpp"

#include <QString>

#include <functional>
#include <optional>

class QFormLayout;

namespace fv::app {

/// The surroundings as the document has them
using SurroundingsNow = std::function<const scene::Surroundings&()>;
/// Makes an edit of the surroundings: `edit` on a copy of the document's, set as one undo step a gesture
/// of the panel's controls (Controls::gesture)
using EditSurroundings = std::function<void(const std::function<void(scene::Surroundings&)>& edit)>;

/// The Light tab's rows of the physical sky in its Environment section (the old app's LightingPanel's
/// Environment › Sky): a hint, the Air (how far one sees through it, on a log track), and the clouds'
/// tiers (low clouds with their kind and depth, altocumulus, cirrus), their arrangement, and the wind they
/// drift on, each shown while it applies. They show while the environment is the physical sky.
void addSkyRows(Controls& controls, QFormLayout* form, SurroundingsNow now, EditSurroundings edit);

/// The Sun section's rows of the physical sky's clock and of the sun's place (the old app's Sun section):
/// the sun dial (drag the sun; under the sky its day's arc and stops, the camera where the view looks
/// from, `viewAzimuth`), and under the sky the time of day, its stops and season, the moon and its phase,
/// and the night sky. Added where the section is: after its Sunlight switch, before its Azimuth.
void addSunClockRows(Controls&                              controls,
                     QFormLayout*                           form,
                     SurroundingsNow                        now,
                     EditSurroundings                       edit,
                     std::function<std::optional<double>()> viewAzimuth);

/// Whether the surroundings are the physical sky's
bool underSky(const scene::Surroundings& surroundings);

/// What the camera's metering under the physical sky adds to the Exposure slider, a line under Follow the
/// sky (the old app's Exposure panel's skyHint): the stops it opens up for the sun's height (for shade with
/// the sun off), those it holds back for a bright sky behind the figure, and the stops for what the clouds
/// take of the light as the renderer measured it (`reading`); empty while it adds nothing
QString skyMeterHint(const scene::Surroundings& surroundings, const scene::CloudReading& reading);

/// The Camera tab's hint under Follow the sky (skyMeterHint), shown while it says something; the clouds'
/// reading, which comes in as the sky settles, is looked at again while it shows
void addSkyMeterHint(Controls& controls, QFormLayout* form, SurroundingsNow now, std::function<scene::CloudReading()> reading);

}  // namespace fv::app
