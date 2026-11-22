#pragma once

#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace fv::scene {

/// A material edit's value: a number, a switch, a text (an alpha mode, a map's library path, a named
/// metal) or a colour, linear
using EditValue = std::variant<float, bool, std::string, glm::vec3>;

/// What an edit takes
enum class EditType : uint8_t { Number, Switch, Text, Color };

/// One of the values the Material tab edits (the old app's `material.set` values, which a scene
/// file's `edits` keep by these names)
struct EditKey {
  std::string_view name;                     ///< as a scene file's `edits` and the old app's material.set name it
  EditType         type = EditType::Number;  ///< what it takes
  /// A number's range: one past it is taken at its end, as the old renderer took it
  float lo = 0.0f;
  float hi = 1.0f;
  /// This renderer draws it; the rest are kept, saved and shown for a renderer that draws them
  bool drawn = false;
  /// A DAZ surface's alone (a map swapped, a bake, a fabric): a glTF model's material refuses it, as
  /// the old renderer refused it on a model
  bool figureOnly = false;
};

/// Every edit, in the order the Material tab lists them
std::span<const EditKey> editKeys();
/// The edit of that name; none for one there isn't
const EditKey* findEditKey(std::string_view name);

/// The edits' names, as a scene file has them
namespace edit {
inline constexpr std::string_view kColor              = "color";
inline constexpr std::string_view kRoughness          = "roughness";
inline constexpr std::string_view kMetalness          = "metalness";
inline constexpr std::string_view kOpacity            = "opacity";
inline constexpr std::string_view kAlphaMode          = "alphaMode";
inline constexpr std::string_view kDoubleSided        = "doubleSided";
inline constexpr std::string_view kNormalStrength     = "normalStrength";
inline constexpr std::string_view kBumpStrength       = "bumpStrength";
inline constexpr std::string_view kSpecular           = "specular";
inline constexpr std::string_view kClearcoat          = "clearcoat";
inline constexpr std::string_view kClearcoatRoughness = "clearcoatRoughness";
inline constexpr std::string_view kEmissive           = "emissive";
inline constexpr std::string_view kEmissiveIntensity  = "emissiveIntensity";
inline constexpr std::string_view kIrisColor          = "irisColor";
inline constexpr std::string_view kIrisStrength       = "irisStrength";
inline constexpr std::string_view kScleraColor        = "scleraColor";
inline constexpr std::string_view kRecolor            = "recolor";
inline constexpr std::string_view kRecolorStrength    = "recolorStrength";
inline constexpr std::string_view kTone               = "tone";
inline constexpr std::string_view kToneStrength       = "toneStrength";
inline constexpr std::string_view kMakeupColor        = "makeupColor";
inline constexpr std::string_view kMakeupWeight       = "makeupWeight";
inline constexpr std::string_view kScatterScale       = "scatterScale";
inline constexpr std::string_view kBaseMap            = "baseMap";
inline constexpr std::string_view kOpacityMap         = "opacityMap";
inline constexpr std::string_view kNormalMap          = "normalMap";
inline constexpr std::string_view kBumpMap            = "bumpMap";
inline constexpr std::string_view kRoughnessMap       = "roughnessMap";
inline constexpr std::string_view kUvScaleU           = "uvScaleU";
inline constexpr std::string_view kUvScaleV           = "uvScaleV";
inline constexpr std::string_view kUvOffsetU          = "uvOffsetU";
inline constexpr std::string_view kUvOffsetV          = "uvOffsetV";
inline constexpr std::string_view kUvRotation         = "uvRotation";
inline constexpr std::string_view kFabric             = "fabric";
inline constexpr std::string_view kFabricScale        = "fabricScale";
inline constexpr std::string_view kFabricStrength     = "fabricStrength";
inline constexpr std::string_view kMicroDetail        = "microDetail";
inline constexpr std::string_view kSweat              = "sweat";
inline constexpr std::string_view kSheenColor         = "sheenColor";
inline constexpr std::string_view kSheenRoughness     = "sheenRoughness";
inline constexpr std::string_view kMetal              = "metal";

/// The alpha modes an edit names: kHash is the old renderer's stochastic cut, drawn as a blend here
inline constexpr std::string_view kOpaque = "opaque";
inline constexpr std::string_view kCutout = "cutout";
inline constexpr std::string_view kHash   = "hash";
inline constexpr std::string_view kBlend  = "blend";
}  // namespace edit

/// Whether `key` swaps one of a DAZ surface's maps (baseMap ... roughnessMap): an edit its materials are
/// lowered again for, as its images change
bool isMapEdit(std::string_view key);
/// The edits that swap one of a DAZ surface's maps (isMapEdit), in the Material tab's order
std::span<const std::string_view> mapEditKeys();
/// The edits a DAZ figure's materials are made again for (daz::restyle): its maps swapped (mapEditKeys)
/// and a tint (recolor, recolorStrength), which is baked into its colour's image
std::span<const std::string_view> remadeEditKeys();

/// What the user changed of a material over what its file and presets gave (the old renderer's
/// mat::Edits): a value for each edit made, none for the rest, which keep the material's own.
class MaterialEdits {
public:
  /// Sets the edit `key` to `value`, or takes it off (none): a number taken within its range, a colour
  /// within 0 to 1, a map's path as the library has it ("/Runtime/Textures/..."), an alpha mode, a
  /// metal or a fabric one of those there are ("" none)
  /// @return what is wrong with it, for the user; empty once it is set
  std::string set(std::string_view key, const std::optional<EditValue>& value);
  /// The edit `key`'s value; none when it isn't edited
  const EditValue*           find(std::string_view key) const;
  std::optional<float>       number(std::string_view key) const;
  std::optional<bool>        flag(std::string_view key) const;
  std::optional<std::string> text(std::string_view key) const;
  std::optional<glm::vec3>   color(std::string_view key) const;
  bool                       has(std::string_view key) const { return find(key) != nullptr; }
  bool                       empty() const { return m_values.empty(); }
  /// Every edit made, by name
  const std::map<std::string, EditValue, std::less<>>& values() const { return m_values; }
  /// The edits of `keys` alone; all of them without
  MaterialEdits only(std::span<const std::string_view> keys) const;

  bool operator==(const MaterialEdits&) const = default;

private:
  std::map<std::string, EditValue, std::less<>> m_values;
};

/// A named metal a surface can be (the `metal` edit): what it reflects head-on, and its reflectance
/// toward grazing over Schlick's from that (OpenPBR's F82 tint), from measured optical constants (the
/// old renderer's figure/materials/metals.cpp)
struct Metal {
  std::string_view key;
  glm::vec3        f0;        ///< linear, head-on
  glm::vec3        edgeTint;  ///< not drawn yet
};
/// Every named metal, in the Material tab's order
std::span<const Metal> metals();
/// The metal of that key; none for one there isn't
const Metal* findMetal(std::string_view key);
/// The built-in fabrics a surface can wear as a detail layer (the `fabric` edit), by key
std::span<const std::string_view> fabrics();

/// A light a material gives off, as the Material tab splits it: a colour within 0 to 1 and how strong
/// it is, their product the material's emissive
struct EmissiveSplit {
  glm::vec3 color     = glm::vec3(0.0f);  ///< linear, within 0 to 1
  float     intensity = 1.0f;             ///< what the colour is times (the `emissiveIntensity` edit)
};
/// `material`'s light as its colour and its strength (Material::emissiveStrength), as the old app showed
/// them: a glTF's emissiveFactor and KHR_materials_emissive_strength, a DAZ emitter's colour and brightness
EmissiveSplit splitEmissive(const Material& material);
/// Gives `material` the light of `color` at `strength`: a colour past 1 (a warm temperature's red)
/// stops at 1, its excess going into the strength, as the old renderer's lowering had it
void setEmission(Material& material, const glm::vec3& color, float strength);

/// Lays `edits` over `material`, the drawn ones (EditKey::drawn): its colour (a named metal's where it
/// has none of its own edited and no map), opacity (seen through below 1), alpha mode, roughness,
/// metalness, specular, normal map's strength, its light, a clear coat as its second, sharper
/// reflection (Material::specular2), and its maps' tiling, offset and turn over their own. A swapped map
/// is a DAZ surface's, lowered again (isMapEdit).
void applyEdits(Material& material, const MaterialEdits& edits);

/// Each material's key, as a scene file names its edits: its name ("Material-<n>" for one with none, its
/// place), then "#n" for the n-th after the first of that name ("Body#1")
std::vector<std::string> materialKeys(std::span<const Material> materials);
/// The same keys for materials named `names`, in order (a DAZ figure's surfaces, before they are
/// lowered): materialKeys() is this of their names, so the two never part
std::vector<std::string> nameKeys(std::span<const std::string> names);

/// What a surface is, as its name says (the old renderer's mat::Kind): what the Material tab groups it by
/// and which of a figure's choices reach it
enum class SurfaceKind : uint8_t { Skin, Cornea, Eye, Lashes, Nails, Teeth, Mouth, Hair, Other };

/// The library paths of a DAZ surface's maps, by the slots the Material tab swaps them in; empty for none
struct SurfaceMaps {
  std::string base;       ///< its base colour's (the baseMap edit)
  std::string opacity;    ///< its cutout's (opacityMap)
  std::string normal;     ///< its normal map's (normalMap)
  std::string bump;       ///< its bump's (bumpMap)
  std::string roughness;  ///< its main reflection's roughness's (roughnessMap)

  bool operator==(const SurfaceMaps&) const = default;
};

/// A map a DAZ surface's channel reads, as the Material tab lists them all
struct SurfaceTexture {
  std::string channel;  ///< the channel's name ("Translucency Color")
  std::string path;     ///< the map's library path

  bool operator==(const SurfaceTexture&) const = default;
};

/// What a model's material is a surface of, as the Material tab shows it and a figure's choices find it
struct SurfaceFacts {
  std::string group;  ///< what it belongs to, for the list's headings: a DAZ item ("Genesis 9 Eyes"); empty for none
  SurfaceKind kind = SurfaceKind::Other;
  std::string shader;           ///< the shader its channels are, as DAZ names it ("Iray Uber"); empty for a glTF's
  bool        body    = false;  ///< a figure's own: its skin, eyes, mouth, lashes and brows, not what it wears
  bool        strands = false;  ///< strand hair, drawn as ribbons coloured root to tip
  bool        makeup  = false;  ///< it has a makeup layer (PBRSkin's)
  bool        iris    = false;  ///< an eye's surface that shows its iris (an iris colour bakes into it)
  bool        sclera  = false;  ///< one that shows the eye's white
  SurfaceMaps maps;             ///< its maps, which can be swapped; none for a glTF's (its images are its file's)
  std::vector<SurfaceTexture> textures;  ///< every map its channels read, in their order; none for a glTF's
  /// The figure's material preset (MaterialChoices, a library path) that set it last; empty: as it came
  std::string preset;

  bool operator==(const SurfaceFacts&) const = default;
};

/// A model's materials made again (a DAZ figure's with other presets, a map swapped, the user's edits):
/// in place of its own, with the images they read and what each is a surface of
struct MaterialSet {
  std::vector<Material>                     materials;  ///< in place of the model's, one for one
  std::vector<std::shared_ptr<const Image>> images;     ///< what their textures' indices name
  std::vector<SurfaceFacts>                 surfaces;   ///< one a material, or none when nothing is known of them
};

/// The material presets chosen for a DAZ figure from the content library, by library path, in the order
/// they go on over its own (a scene file's worn items' colours, materialPresets, skin, eyes, makeup,
/// materialPresetsOver, tattoos and shaders): its worn items' colours, the presets, then the skin on its
/// skin, the eyes on its eyes and the makeup on its skin, then those laid over them, the tattoos, and
/// each surface's shader
struct MaterialChoices {
  /// A layered image laid over the skin (a tattoo), shown or not, at an opacity (not drawn yet)
  struct Tattoo {
    std::string rel;                                     ///< its preset's library path
    bool        on                              = true;  ///< shown
    float       opacity                         = 1.0f;  ///< 0 to 1
    bool        operator==(const Tattoo&) const = default;
  };
  /// A shader preset on a surface: a whole one, and options over it
  struct Shader {
    std::string              rel;  ///< "" for none: the options alone
    std::vector<std::string> options;
    bool                     operator==(const Shader&) const = default;
  };

  std::vector<std::string>   presets;      ///< opened onto it, in order
  std::optional<std::string> skin;         ///< the skin chosen; "" its own; none when it was never chosen
  std::optional<std::string> eyes;         ///< as the skin
  std::optional<std::string> makeup;       ///< as the skin: "" the skin's own makeup
  std::vector<std::string>   presetsOver;  ///< laid over the skin and eyes chosen (a lip colour), which stay chosen
  std::vector<Tattoo>        tattoos;      ///< bottom up
  std::vector<std::pair<std::string, Shader>> shaders;  ///< by the key of the material it is on (materialKeys)
  /// The colour preset chosen for each worn item (a scene file's worn `color`), by the item's key
  /// (daz::EditableFigure::Item::key): a library path laid over its surfaces as they came, after the
  /// presets above and in place of what they did to it (the old app's order), before the shaders; ""
  /// its own (the file's null): as it came. An item not listed is as it was worn.
  std::vector<std::pair<std::string, std::string>> colors;

  bool empty() const {
    return presets.empty() && !skin && !eyes && !makeup && presetsOver.empty() && tattoos.empty() && shaders.empty()
           && colors.empty();
  }
  bool operator==(const MaterialChoices&) const = default;
};

}  // namespace fv::scene
