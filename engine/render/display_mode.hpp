#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace fv::render {

/// How the viewport draws the scene (View › Display; the old app's Display menu and its renderer's debug
/// views): the picture, a look at the scene that is still a picture (Clay, Wire, Exposure), or a view that
/// checks the scene in the picture's place, a display value a pixel (shaders/display_modes.h). A saved
/// image shows the mode as the viewport does, as the old app's did.
enum class DisplayMode : uint8_t {
  Shaded,    ///< materials, lights and shadows
  Clay,      ///< one neutral material on everything, lit as the picture is: shape and pose
  Wire,      ///< the picture, the edges of the triangles the camera meets over it in red
  Normals,   ///< each surface's shading normal (its normal and detail maps with it) as a colour
  Exposure,  ///< the picture in false colour: a band a stop about mid grey, and where it clips or crushes
  Material,  ///< a colour for each material
  Object,    ///< a colour for each prop's node: a figure's body, each garment, its hair
  Density,   ///< how large the triangles are, from half a millimetre (violet) to half a metre (yellow)
  Facing,    ///< magenta where the shading normal turns away from the eye though the face doesn't
  Time,      ///< how long each pixel took the GPU against the frame's average, and what took the frame's time
  Samples,   ///< how many samples each pixel of the still needs before its noise settles
  Count,
};

/// Every mode, in the menu's order
inline constexpr std::array<DisplayMode, size_t(DisplayMode::Count)> kDisplayModes = {
    DisplayMode::Shaded,   DisplayMode::Clay,     DisplayMode::Wire,   DisplayMode::Normals,
    DisplayMode::Exposure, DisplayMode::Material, DisplayMode::Object, DisplayMode::Density,
    DisplayMode::Facing,   DisplayMode::Time,     DisplayMode::Samples};

/// The samples a still of display values takes (a mode that doesn't showLight): its edges smoothed,
/// which takes far fewer than light does; Time's mean times settle by then too
inline constexpr uint32_t kFlatStillSamples = 64;

/// The mode's name in the settings, as the old app's DisplayMode has it ("shaded", "wireframe", ...)
std::string_view displayKey(DisplayMode mode);
/// The mode a settings name stands for; none for a name it doesn't know
std::optional<DisplayMode> displayModeOf(std::string_view key);
/// The mode's name as the menu and the stats show it ("Shaded", "Wire", ...)
std::string_view displayName(DisplayMode mode);
/// Whether the views that check the scene list it: a row of their own in the old menu
bool checksScene(DisplayMode mode);

/// What the camera's rays draw in the mode: a shaderio::kDisplay value (PathFrame::display)
uint32_t pathView(DisplayMode mode);
/// How the develop pass shows the light in the mode: a shaderio::kDevelop value (DevelopPush::view)
uint32_t developView(DisplayMode mode);
/// Whether the mode shows the scene's light, developed through the look (its denoisers and Ray
/// Reconstruction with it), rather than display values, which are shown as they are
bool showsLight(DisplayMode mode);
/// Whether going from `from` to `to` keeps what the still's samples hold: only how it is developed changes
bool keepsStill(DisplayMode from, DisplayMode to);
/// The samples a still takes in the mode, of the settings' `stillSamples`
uint32_t stillSamplesIn(DisplayMode mode, uint32_t stillSamples);

}  // namespace fv::render
