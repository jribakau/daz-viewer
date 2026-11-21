#pragma once

#include "engine/scene/material_edits.hpp"

#include <glm/glm.hpp>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fv::app {

/// A surface as the Material tab shows its values: its material as drawn, what the user changed of it,
/// and what it is a surface of (none for a glTF's)
struct SurfaceView {
  const scene::Material*      material = nullptr;  ///< as drawn, the edits on it
  const scene::MaterialEdits* edits    = nullptr;  ///< what the user changed of it
  const scene::SurfaceFacts*  facts    = nullptr;  ///< what it is a surface of; none for a glTF's
  bool                        daz      = false;    ///< a DAZ figure's: its maps can be swapped
  /// The surface's kind: its facts', else something made of stuff (a glTF's)
  scene::SurfaceKind kind() const { return facts ? facts->kind : scene::SurfaceKind::Other; }
};

/// The Material tab's sections, in order
enum class ValueSection : uint8_t { Surface, Highlights, Opacity, Glow, Maps };
/// How a value is edited
enum class ValueControl : uint8_t { Slider, Color, Select, Switch };

/// One value of a surface as the Material tab edits it (the old app's surfaceValues.ts SURFACE_VALUES, and
/// the Wardrobe tab's tiling): its section, its control, its label and tooltip, its slider's range and
/// unit, and when it can matter. A value this renderer doesn't draw (scene::EditKey::drawn) shows only
/// while a surface has an edit of it, so a file's edit can be seen and taken off.
struct ValueDef {
  std::string_view key;                              ///< the edit's (scene::edit)
  ValueSection     section = ValueSection::Surface;  ///< the section its row is in
  ValueControl     control = ValueControl::Slider;   ///< how it is edited
  std::string_view label;                            ///< its row's
  std::string_view tip;                              ///< empty for none
  double           min    = 0.0;                     ///< the slider's ends
  double           max    = 1.0;
  double           step   = 0.01;  ///< what a value is rounded to
  int              digits = 2;     ///< the number's, shown
  std::string_view unit;           ///< beside the number ("×", "°"); empty for none
  bool             grows = false;  ///< a surface past `max` keeps a range that reaches it
  /// When it can matter on a surface; none: always
  bool (*shows)(const SurfaceView&) = nullptr;
};

/// Every value, in the tab's order
std::span<const ValueDef> valueDefs();
/// The value of the edit `key`; none for one the tab doesn't show
const ValueDef* findValueDef(std::string_view key);

/// The values of `section` the tab shows for `surfaces` (those an edit goes to): each that can matter on
/// one of them, or that one has an edit of
std::vector<const ValueDef*> rowsOf(std::span<const SurfaceView> surfaces, ValueSection section);

/// What the surface shows for `key`: its edit, else what its material draws, else the old app's default
scene::EditValue valueOf(const SurfaceView& surface, std::string_view key);
/// The value as a number (a switch 0 or 1), for a slider
double numberOf(const SurfaceView& surface, std::string_view key);
/// The surfaces don't all show the same for `key`
bool isMixed(std::span<const SurfaceView> surfaces, std::string_view key);
/// One of the surfaces has an edit of `key`
bool isEdited(std::span<const SurfaceView> surfaces, std::string_view key);
/// The value's number multiplies a map on the surface (its roughness a roughness map's), so it reads as a
/// factor ("×") rather than what the surface shows
bool isFactor(const SurfaceView& surface, std::string_view key);
/// The row's tooltip: what it is, that it multiplies a map, that the surfaces differ, that it isn't drawn yet
std::string tipOf(const ValueDef& def, std::span<const SurfaceView> surfaces);

/// A value set or taken off (none), as the session takes them
using ValueChange = std::pair<std::string, std::optional<scene::EditValue>>;

/// What the Surface section's Reset takes off (the old app's valuesReset): the old app's surface values
/// and the named metal, not the bakes the Eyes and Skin sections set (an iris colour, a tone, a makeup),
/// a surface's maps, tiling or fabric
std::vector<ValueChange> valuesReset();

/// One of the looks a surface made of stuff takes in one click (the old app's materialLooks.ts): the
/// physical values together, which the sliders fine-tune from there
struct Look {
  std::string_view                                           key;     ///< what a surface showing it is told by
  std::string_view                                           label;   ///< its button's
  std::string_view                                           tip;     ///< its button's tooltip
  std::vector<std::pair<std::string_view, scene::EditValue>> values;  ///< what it sets
};
/// Every look, in the grid's order
std::span<const Look> looks();
/// The values a look sets: its own, none for every other value a look sets, and no named metal unless
/// it is a metal's look, so a look never keeps another's opacity, coat or sheen
std::vector<ValueChange> lookValues(const Look& look);
/// The look a surface has: the one whose values it shows, edited, and none other a look sets; none
std::optional<std::string_view> lookOf(const SurfaceView& surface);
/// Whether a look is a metal's, which the named metals go with
bool isMetalLook(std::string_view look);

/// A named metal, as the tab offers it (scene::metals() its colours)
struct MetalChoice {
  std::string_view key;         ///< the `metal` edit's (scene::metals())
  std::string_view label;       ///< its button's
  std::string_view tip;         ///< its button's tooltip
  uint32_t         swatch = 0;  ///< 0xrrggbb, sRGB: its colour head-on
};
/// Every named metal, in the grid's order
std::span<const MetalChoice> metalChoices();
/// The values a named metal sets: the metal, and the colour back to the surface's own so the metal's
/// shows; none takes the metal off and leaves the colour
std::vector<ValueChange> metalValues(const MetalChoice* metal);
/// The named metal a surface is; none
std::optional<std::string_view> metalOf(const SurfaceView& surface);

/// What a surface's kind is called ("Skin", "Eye")
std::string_view kindLabel(scene::SurfaceKind kind);
/// A surface's name as the tab lists it: DAZ names sides as the figure sees them, so "Eye Left" is
/// "Eye Left (figure's left)"
std::string surfaceLabel(std::string_view name);

/// The part of a figure a Library material preset is for by its name, its folders and its type (the old
/// Library's skinSub): what the Library puts it on as, when no Change button asked
enum class PresetPart : uint8_t {
  Any,     ///< none it says: it goes where it lands
  Tattoo,  ///< a tattoo, on the skin where it reaches it
  Makeup,  ///< makeup or a lipstick, in place of the makeup on
  Eyes,    ///< a set of eyes, in place of those on
  Shader,  ///< a shader preset, on the surface picked
};
/// What the Library material preset at library path `path`, its kind told by `type` (its manifest's
/// content type or its declared type, as library::File has it), is for
PresetPart presetPartOf(std::string_view path, std::string_view type);

}  // namespace fv::app
