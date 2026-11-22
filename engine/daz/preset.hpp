#pragma once

#include "engine/daz/library.hpp"
#include "engine/daz/material.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace fv::daz {

/// A material of a loaded asset as presets find it, until it is lowered: whose it is, which surface it
/// is, and its channels
struct Surface {
  uint32_t    item = 0;  ///< the file it came in: 0 the asset, then each worn item's in the order read
  std::string node;      ///< its node's name ("Genesis9Eyes"), as a hierarchical preset names it
  std::string group;     ///< its surface's name ("EyeMoisture Left")
  std::string shader;    ///< the shader it is (shaderOf())
  Channels    channels;
  bool        strands = false;  ///< it is a strand hair's, drawn as ribbons
  std::string worn;             ///< the key of the worn item it is of (EditableFigure::Item::key); empty: none
};

/// The shader a material (a scene's, a preset's) is: the definition it names in another file ("PBRSkin"
/// for "/data/…/PBRSkin.dsf#PBRSkin"), else its extra block's ("studio/material/uber_iray"); empty when
/// it says neither
std::string shaderOf(Element material);

/// The fewest values a preset sets on a surface for it to be a whole material, which starts the surface
/// from its own shader when it is another: a character's skin or eyes set hundreds, an option (a gloss,
/// a lip colour) a few
constexpr size_t kWholeMaterial = 40;

/// What a preset did
struct PresetResult {
  size_t                   changed = 0;  ///< surfaces it set something on
  std::vector<std::string> missing;      ///< surfaces it names that the asset hasn't, a name each
  std::vector<size_t>      surfaces;     ///< those it set something on, by their place in the span, each once
  size_t mostValues = 0;  ///< the most values it set on one surface: kWholeMaterial or more is a whole material
};

/// Lays the material preset `preset` (a .duf of scene.animations setting
/// `<node>#materials/<surface>:?<channel>/value`, its image, or its image_file) over `surfaces`, as
/// DAZ Studio does with the item `selection` (a Surface::item) selected:
/// - a node named (Genesis9Eyes, or a chain of its scene's nodes, name://@selection/Genesis9:/Genesis9Eyes:,
///   to the innermost) is the surfaces of that name on the node of that name; the surface of that name
///   on the selection when no node has it, as a preset made for another item (brows of another style)
///   sets its values there but keeps the maps it would take off;
/// - name://@selection is the selection's surfaces of that name; one that names no surface (a shader
///   preset's, "materials:"), the selection's surfaces of the preset's shader (a hair colour's onto
///   its strands, not its scalp).
/// A surface's name stands for those it was split into when none has it ("Eyelashes" for Eyelashes
/// Upper and Eyelashes Lower), then for those it ends after a product's prefix ("Base" for FE Base).
/// A whole material (kWholeMaterial values or more) whose scene material is another shader than the
/// surface's (PBRSkin over Iray Uber) starts the surface from the definition it names, then the scene
/// material's channels, before its values. Its UV set choices are left out. With `anyShader`, a preset
/// that names no surface goes on the selection's surfaces whatever their shader: a shader preset put on
/// the surfaces picked.
PresetResult applyPreset(AssetStore& store, const DsonFile& preset, std::span<Surface> surfaces, uint32_t selection, bool anyShader = false);

/// What a preset is as a shader preset, one that sets the surfaces picked and names none ("materials:?…"),
/// as the old app told them apart to refuse those it couldn't show
enum class ShaderPreset : uint8_t {
  None,         ///< it isn't one: it names the surfaces it sets
  NoValues,     ///< it only switches the shader, setting nothing to show (a product's "!" bare shader)
  OtherShader,  ///< a shader this renderer doesn't draw (3Delight's, an MDL brick: not Iray Uber, PBRSkin or a hair's)
  Whole,        ///< a whole material (kWholeMaterial values or more), in place of what a surface had
  Option,       ///< a few values over the shader a surface has (a gloss, a colour)
};
/// What `preset` is as a shader preset
ShaderPreset shaderPresetOf(const DsonFile& preset);

}  // namespace fv::daz
