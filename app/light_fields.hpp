#pragma once

#include "app/controls.hpp"
#include "engine/doc/document.hpp"

#include <QString>

#include <array>
#include <cstdint>
#include <functional>

class QFormLayout;

namespace fv::session {
class Session;
}

namespace fv::app {

/// A light's colour by its temperature, as the old app's swatches named them (color.ts LIGHTS)
struct LightTemperature {
  float       kelvin = 0.0f;  ///< its temperature, kelvin
  const char* name   = "";    ///< what the old app's swatch called it ("Halogen"), in English
};
/// The temperatures a light's colour is offered at, warmest first
inline constexpr std::array<LightTemperature, 9> kLightTemperatures = {{{1900.0f, "Candle"},
                                                                        {2700.0f, "Warm bulb"},
                                                                        {3200.0f, "Halogen"},
                                                                        {4000.0f, "Cool white"},
                                                                        {5000.0f, "Noon sun"},
                                                                        {5600.0f, "Photo daylight"},
                                                                        {6500.0f, "Daylight"},
                                                                        {8000.0f, "Overcast"},
                                                                        {10000.0f, "Blue sky"}}};

/// The temperature of kLightTemperatures `color` (linear) is, by its place there; -1 for a colour of none
int temperatureOf(const glm::vec3& color);

/// Adds a Temperature row to `form` (the old app's colour swatches of a light's temperature, under a
/// colour): the one of kLightTemperatures the colour get() gives is, if any; choosing one sets that
/// colour (`set`, linear)
void addTemperatureChoice(Controls&                      controls,
                          QFormLayout*                   form,
                          std::function<glm::vec3()>     get,
                          std::function<void(glm::vec3)> set,
                          std::function<bool()>          enabled = {});

/// `light` made a light of `type`: a point's and a spot's size the same sphere, a directional light's
/// the old app's (its 5 cm radius read as a sun's: sharp) going to one and its 5 cm sphere coming back
doc::PropLight withType(doc::PropLight light, scene::Light::Type type);

/// Adds the rows of a light prop's editor to `form` (the old app's PropInspector Light section): its
/// type, colour and the temperature that colour is, strength (candela, a directional light's lux), size
/// (a sphere's radius, a directional light's disk across), a spot's cone and hard centre, and its group
/// in the light mix. Each change is an undo step through `session` on the light prop `which()` names; its
/// rows are disabled while it names none.
void addLightFields(Controls& controls, QFormLayout* form, session::Session& session, std::function<uint32_t()> which);

}  // namespace fv::app
