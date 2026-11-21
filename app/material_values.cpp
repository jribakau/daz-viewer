#include "app/material_values.hpp"

#include "engine/scene/color.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <regex>

namespace fv::app {

namespace {
using scene::SurfaceKind;
namespace edit = scene::edit;

// Two values show the same when they are this close: a slider's step apart is a change
constexpr float kNear = 0.005f;
// The old app's slider ends past a unit's (surfaceValues.ts), and the Wardrobe tab's tiling's
constexpr double kMostNormal   = 3.0;
constexpr double kMostBump     = 2.0;
constexpr double kMostDetail   = 2.0;
constexpr double kMostGlow     = 20.0;  // grows for a surface already brighter
constexpr double kLeastScatter = 0.1;
constexpr double kMostScatter  = 3.0;
constexpr double kScatterStep  = 0.05;
constexpr double kLeastTiles   = 0.1;
constexpr double kMostTiles    = 20.0;
constexpr double kTilesStep    = 0.05;
constexpr double kHalfTurn     = 180.0;  // degrees either way
constexpr double kMostOffset   = 1.0;    // a tile either way: past it the maps repeat as they were
constexpr double kDegreeStep   = 1.0;
constexpr double kLeastFabric  = 0.1;
constexpr double kMostFabric   = 10.0;
// what an undrawn value reads before it is edited: the old renderer's defaults
constexpr float kDefaultSheenRoughness = 0.5f;

bool always(const SurfaceView&) {
  return true;
}
// a value this renderer doesn't draw: shown only where it is edited (rowsOf)
bool notDrawn(const SurfaceView&) {
  return false;
}
bool notStrands(const SurfaceView& s) {
  return !s.facts || !s.facts->strands;
}
// a figure's skin, eyes, hair and the rest aren't metal unless their file says so
bool metalMatters(const SurfaceView& s) {
  return notStrands(s) && (s.kind() == SurfaceKind::Other || s.material->metallic > 0.0f);
}
bool hasNormalMap(const SurfaceView& s) {
  return s.material->normalTexture.image.has_value();
}
// a pure metal's reflection comes from its colour alone; a map's dark parts aren't pure metal
bool specularMatters(const SurfaceView& s) {
  return s.material->metallic < 1.0f || s.material->metallicRoughnessTexture.image.has_value();
}
bool coatMatters(const SurfaceView& s) {
  const bool eye = s.kind() == SurfaceKind::Eye || s.kind() == SurfaceKind::Cornea;
  return notStrands(s) && (!eye || s.material->specular2 > 0.0f);
}
bool coated(const SurfaceView& s) {
  return s.material->specular2 > 0.0f;
}
// an opacity left to an alpha mode edited opaque does nothing
bool opacityMatters(const SurfaceView& s) {
  return !(s.edits && s.edits->text(edit::kAlphaMode) == edit::kOpaque);
}
bool glows(const SurfaceView& s) {
  return s.material->emits();
}
bool daz(const SurfaceView& s) {
  return s.daz;
}

using Section              = ValueSection;
using Control              = ValueControl;
constexpr ValueDef kDefs[] = {
    // what it is made of
    {.key = edit::kColor, .control = Control::Color, .label = "Base color", .shows = notStrands},
    {.key = edit::kRoughness, .label = "Roughness", .tip = "How far its highlights spread: 0 a mirror, 1 none to see", .shows = always},
    {.key = edit::kMetalness, .label = "Metalness", .shows = metalMatters},
    {.key = edit::kNormalStrength, .label = "Normal strength", .tip = "How deep the normal map's relief is", .max = kMostNormal, .shows = hasNormalMap},
    {.key = edit::kBumpStrength, .label = "Bump strength", .max = kMostBump, .shows = notDrawn},
    {.key   = edit::kMicroDetail,
     .label = "Micro detail",
     .tip   = "Fine creases and pores that break up the skin's highlights",
     .max   = kMostDetail,
     .shows = notDrawn},
    {.key = edit::kSweat, .label = "Sweat", .tip = "A film of sweat that grows from the forehead, spine and underarms as this rises", .shows = notDrawn},
    {.key = edit::kIrisColor, .control = Control::Color, .label = "Iris colour", .tip = "Baked into the eye texture", .shows = notDrawn},
    {.key = edit::kIrisStrength, .label = "Iris strength", .shows = notDrawn},
    {.key = edit::kScleraColor, .control = Control::Color, .label = "Sclera", .shows = notDrawn},
    {.key = edit::kRecolor, .control = Control::Color, .label = "Recolour", .tip = "Moves its colour's mean, its detail kept", .shows = notDrawn},
    {.key = edit::kRecolorStrength, .label = "Recolour strength", .shows = notDrawn},
    {.key     = edit::kTone,
     .control = Control::Color,
     .label   = "Skin tone",
     .tip     = "Moves every skin surface by the same shift, so their seams stay matched",
     .shows   = notDrawn},
    {.key = edit::kToneStrength, .label = "Tone strength", .shows = notDrawn},
    {.key = edit::kMakeupColor, .control = Control::Color, .label = "Makeup", .shows = notDrawn},
    {.key = edit::kMakeupWeight, .label = "Makeup strength", .shows = notDrawn},
    {.key   = edit::kScatterScale,
     .label = "Scatter distance",
     .tip   = "How far light spreads under the skin, times measured human skin's (1)",
     .min   = kLeastScatter,
     .max   = kMostScatter,
     .step  = kScatterStep,
     .unit  = "×",
     .shows = notDrawn},
    // its highlights
    {.key     = edit::kSpecular,
     .section = Section::Highlights,
     .label   = "Specular",
     .tip     = "How much it reflects: 1 is all this surface reflects, and no more",
     .shows   = specularMatters},
    {.key     = edit::kClearcoat,
     .section = Section::Highlights,
     .label   = "Clearcoat",
     .tip     = "A clear layer over the surface, drawn as a second, sharper highlight over its own",
     .shows   = coatMatters},
    {.key = edit::kClearcoatRoughness, .section = Section::Highlights, .label = "Coat roughness", .shows = coated},
    {.key     = edit::kSheenColor,
     .section = Section::Highlights,
     .control = Control::Color,
     .label   = "Sheen",
     .tip     = "A soft rim of light at grazing angles, as velvet, satin and brushed cotton catch it",
     .shows   = notDrawn},
    {.key = edit::kSheenRoughness, .section = Section::Highlights, .label = "Sheen roughness", .shows = notDrawn},
    // what shows through it
    {.key = edit::kOpacity, .section = Section::Opacity, .label = "Opacity", .shows = opacityMatters},
    {.key     = edit::kAlphaMode,
     .section = Section::Opacity,
     .control = Control::Select,
     .label   = "Alpha mode",
     .tip     = "Cutout is all or nothing at half opacity. Blend keeps soft edges and sheer parts",
     .shows   = always},
    {.key = edit::kDoubleSided, .section = Section::Opacity, .control = Control::Switch, .label = "Double sided", .shows = notDrawn},
    // the light it gives off
    {.key = edit::kEmissive, .section = Section::Glow, .control = Control::Color, .label = "Emissive", .shows = always},
    {.key = edit::kEmissiveIntensity, .section = Section::Glow, .label = "Emissive power", .max = kMostGlow, .grows = true, .shows = glows},
    // how its maps lie on it
    {.key     = edit::kUvScaleU,
     .section = Section::Maps,
     .label   = "Tiles across",
     .tip     = "How many times the maps repeat across (U), times the surface's own tiling",
     .min     = kLeastTiles,
     .max     = kMostTiles,
     .step    = kTilesStep,
     .unit    = "×",
     .shows   = daz},
    {.key     = edit::kUvScaleV,
     .section = Section::Maps,
     .label   = "Tiles down",
     .tip     = "How many times the maps repeat down (V), times the surface's own tiling",
     .min     = kLeastTiles,
     .max     = kMostTiles,
     .step    = kTilesStep,
     .unit    = "×",
     .shows   = daz},
    {.key     = edit::kUvOffsetU,
     .section = Section::Maps,
     .label   = "Offset across",
     .tip     = "Slides the maps across, in tiles",
     .min     = -kMostOffset,
     .max     = kMostOffset,
     .shows   = daz},
    {.key     = edit::kUvOffsetV,
     .section = Section::Maps,
     .label   = "Offset down",
     .tip     = "Slides the maps down, in tiles",
     .min     = -kMostOffset,
     .max     = kMostOffset,
     .shows   = daz},
    {.key     = edit::kUvRotation,
     .section = Section::Maps,
     .label   = "Rotation",
     .tip     = "Turns the maps counter-clockwise",
     .min     = -kHalfTurn,
     .max     = kHalfTurn,
     .step    = kDegreeStep,
     .digits  = 0,
     .unit    = "°",
     .shows   = daz},
    {.key = edit::kFabric, .section = Section::Maps, .control = Control::Select, .label = "Fabric", .shows = notDrawn},
    {.key = edit::kFabricScale, .section = Section::Maps, .label = "Fabric size", .min = kLeastFabric, .max = kMostFabric, .unit = "×", .shows = notDrawn},
    {.key = edit::kFabricStrength, .section = Section::Maps, .label = "Fabric strength", .max = kMostDetail, .shows = notDrawn},
};

// What a look sets: a value of these that a look leaves out goes back to the surface's own
constexpr std::string_view kLookKeys[] = {edit::kRoughness, edit::kMetalness,          edit::kSpecular,
                                          edit::kClearcoat, edit::kClearcoatRoughness, edit::kOpacity,
                                          edit::kAlphaMode, edit::kSheenColor,         edit::kSheenRoughness};
// velvet's pale sheen, 0xcccccc as the old app gave it
constexpr uint32_t kVelvetSheen = 0xcccccc;
// What the Surface section's Reset takes off: the old app's SURFACE_VALUES and the named metal
constexpr std::string_view kResetKeys[] = {edit::kColor,
                                           edit::kRoughness,
                                           edit::kMetalness,
                                           edit::kNormalStrength,
                                           edit::kBumpStrength,
                                           edit::kMicroDetail,
                                           edit::kSweat,
                                           edit::kSpecular,
                                           edit::kClearcoat,
                                           edit::kClearcoatRoughness,
                                           edit::kSheenColor,
                                           edit::kSheenRoughness,
                                           edit::kOpacity,
                                           edit::kAlphaMode,
                                           edit::kDoubleSided,
                                           edit::kEmissive,
                                           edit::kEmissiveIntensity,
                                           edit::kMetal};

const std::vector<Look>& lookTable() {
  using V                              = scene::EditValue;
  static const std::vector<Look> table = {
      {"matte",
       "Matte",
       "Rough, no shine: cotton, chalk, unfinished wood",
       {{edit::kMetalness, V(0.0f)}, {edit::kClearcoat, V(0.0f)}, {edit::kRoughness, V(0.9f)}, {edit::kSpecular, V(0.3f)}}},
      {"satin",
       "Satin",
       "A soft sheen: satin, silk, eggshell paint",
       {{edit::kMetalness, V(0.0f)}, {edit::kClearcoat, V(0.0f)}, {edit::kRoughness, V(0.45f)}, {edit::kSpecular, V(0.5f)}}},
      {"glossy",
       "Glossy",
       "A clear coat over the colour: lacquer, polished plastic",
       {{edit::kMetalness, V(0.0f)},
        {edit::kRoughness, V(0.3f)},
        {edit::kSpecular, V(0.5f)},
        {edit::kClearcoat, V(0.8f)},
        {edit::kClearcoatRoughness, V(0.05f)}}},
      {"leather",
       "Leather",
       "Supple, a soft coat",
       {{edit::kMetalness, V(0.0f)},
        {edit::kRoughness, V(0.5f)},
        {edit::kSpecular, V(0.5f)},
        {edit::kClearcoat, V(0.3f)},
        {edit::kClearcoatRoughness, V(0.35f)}}},
      {"latex",
       "Latex",
       "Tight, wet-look highlights",
       {{edit::kMetalness, V(0.0f)},
        {edit::kRoughness, V(0.15f)},
        {edit::kSpecular, V(0.6f)},
        {edit::kClearcoat, V(1.0f)},
        {edit::kClearcoatRoughness, V(0.02f)}}},
      {"velvet",
       "Velvet",
       "Deep and soft, a pale sheen at the edges",
       {{edit::kMetalness, V(0.0f)},
        {edit::kClearcoat, V(0.0f)},
        {edit::kRoughness, V(1.0f)},
        {edit::kSpecular, V(0.1f)},
        {edit::kSheenColor, V(scene::linearFromSrgb(kVelvetSheen))},
        {edit::kSheenRoughness, V(0.35f)}}},
      {"metal",
       "Metal",
       "Polished metal tinted by the base colour, or one of the metals below",
       {{edit::kMetalness, V(1.0f)}, {edit::kRoughness, V(0.2f)}, {edit::kSpecular, V(0.5f)}, {edit::kClearcoat, V(0.0f)}}},
      {"brushed",
       "Brushed",
       "Brushed or satin metal, tinted by the base colour or one of the metals below",
       {{edit::kMetalness, V(1.0f)}, {edit::kRoughness, V(0.45f)}, {edit::kSpecular, V(0.5f)}, {edit::kClearcoat, V(0.0f)}}},
      {"glass",
       "Glass",
       "See-through and smooth",
       {{edit::kMetalness, V(0.0f)},
        {edit::kClearcoat, V(0.0f)},
        {edit::kRoughness, V(0.02f)},
        {edit::kSpecular, V(1.0f)},
        {edit::kOpacity, V(0.15f)},
        {edit::kAlphaMode, V(std::string(edit::kBlend))}}},
  };
  return table;
}

constexpr MetalChoice kMetals[] = {
    {"gold", "Gold", "Gold as measured: warm yellow, whitening toward its edges", 0xffdea3},
    {"silver", "Silver", "Silver as measured: the brightest white metal, the same to its edges", 0xfefdfc},
    {"copper", "Copper", "Copper as measured: rosy orange, keeping more of its colour toward its edges", 0xf6cfbf},
    {"brass", "Brass", "Brass as measured (70% copper, 30% zinc): pale yellow, a little dimmer toward its edges", 0xf4e5ad},
    {"aluminium", "Aluminium", "Aluminium as measured: bright and cool, dimmer toward its edges", 0xf4f5f6},
    {"chrome", "Chrome", "Chrome as measured: a grey mirror, dimmer still toward its edges", 0xc4c5c4},
    {"iron", "Iron", "Iron as measured, for steel too: a warm grey mirror, dimmer toward its edges", 0xc0beba},
    {"titanium", "Titanium", "Titanium as measured: a warm grey, dimmer toward its edges", 0xcec8c2},
};

constexpr std::string_view kMetalLooks[] = {"metal", "brushed"};
// what tells a shader preset in the Library: its type's word, or the folder DAZ keeps them in
constexpr std::string_view kShaderType   = "shader";
constexpr std::string_view kShaderFolder = "shader presets/";

bool near(const scene::EditValue& a, const scene::EditValue& b) {
  if(a.index() != b.index())
    return false;
  if(const float* x = std::get_if<float>(&a))
    return std::abs(*x - std::get<float>(b)) < kNear;
  if(const glm::vec3* x = std::get_if<glm::vec3>(&a))
    return glm::all(glm::lessThan(glm::abs(*x - std::get<glm::vec3>(b)), glm::vec3(kNear)));
  return a == b;
}

std::string_view alphaName(scene::Material::Alpha alpha) {
  using Alpha = scene::Material::Alpha;
  return alpha == Alpha::Opaque ? edit::kOpaque : alpha == Alpha::Mask ? edit::kCutout : edit::kBlend;
}

// The map a factor multiplies, as its tooltip names it
std::string_view mapOf(std::string_view key) {
  if(key == edit::kRoughness || key == edit::kClearcoatRoughness)
    return "roughness";
  if(key == edit::kMetalness)
    return "metal";
  if(key == edit::kSpecular)
    return "specular";
  if(key == edit::kClearcoat)
    return "weight";
  return "cutout";
}
}  // namespace

std::span<const ValueDef> valueDefs() {
  return kDefs;
}

const ValueDef* findValueDef(std::string_view key) {
  const auto found = std::ranges::find(kDefs, key, &ValueDef::key);
  return found == std::end(kDefs) ? nullptr : &*found;
}

std::vector<const ValueDef*> rowsOf(std::span<const SurfaceView> surfaces, ValueSection section) {
  std::vector<const ValueDef*> out;
  for(const ValueDef& def : kDefs)
    if(def.section == section && std::ranges::any_of(surfaces, [&](const SurfaceView& s) {
         return (def.shows && def.shows(s)) || (s.edits && s.edits->has(def.key));
       }))
      out.push_back(&def);
  return out;
}

scene::EditValue valueOf(const SurfaceView& surface, std::string_view key) {
  if(surface.edits)
    if(const scene::EditValue* edited = surface.edits->find(key))
      return *edited;
  const scene::Material& m = *surface.material;
  if(key == edit::kColor)
    return glm::vec3(m.baseColor);
  if(key == edit::kRoughness)
    return m.roughness;
  if(key == edit::kMetalness)
    return m.metallic;
  if(key == edit::kSpecular)
    return m.specular;
  if(key == edit::kNormalStrength)
    return m.normalScale;
  if(key == edit::kClearcoat)
    return m.specular2;
  if(key == edit::kClearcoatRoughness)
    return m.specular2Roughness;
  if(key == edit::kOpacity)
    return m.baseColor.w;
  if(key == edit::kAlphaMode)
    return std::string(alphaName(m.alpha));
  if(key == edit::kEmissive)
    return scene::splitEmissive(m).color;
  if(key == edit::kEmissiveIntensity)
    return scene::splitEmissive(m).intensity;
  if(key == edit::kDoubleSided)
    return false;
  if(key == edit::kSheenColor)
    return glm::vec3(0.0f);
  if(key == edit::kSheenRoughness)
    return kDefaultSheenRoughness;
  if(key == edit::kSweat || key == edit::kUvOffsetU || key == edit::kUvOffsetV || key == edit::kUvRotation)
    return 0.0f;
  if(key == edit::kFabric || key == edit::kMetal || scene::isMapEdit(key))
    return std::string();
  if(const scene::EditKey* def = scene::findEditKey(key); def && def->type == scene::EditType::Color)
    return glm::vec3(1.0f);  // a bake's colour, none yet: white
  return 1.0f;               // a strength or a scale, as it is
}

double numberOf(const SurfaceView& surface, std::string_view key) {
  const scene::EditValue value = valueOf(surface, key);
  if(const float* number = std::get_if<float>(&value))
    return double(*number);
  if(const bool* flag = std::get_if<bool>(&value))
    return *flag ? 1.0 : 0.0;
  return 0.0;
}

bool isMixed(std::span<const SurfaceView> surfaces, std::string_view key) {
  if(surfaces.size() < 2)
    return false;
  const scene::EditValue first = valueOf(surfaces.front(), key);
  return std::ranges::any_of(surfaces, [&](const SurfaceView& s) { return !near(valueOf(s, key), first); });
}

bool isEdited(std::span<const SurfaceView> surfaces, std::string_view key) {
  return std::ranges::any_of(surfaces, [&](const SurfaceView& s) { return s.edits && s.edits->has(key); });
}

bool isFactor(const SurfaceView& surface, std::string_view key) {
  const scene::Material& m = *surface.material;
  if(key == edit::kRoughness || key == edit::kMetalness)
    return m.metallicRoughnessTexture.image.has_value();
  if(key == edit::kSpecular)
    return m.specularTexture.image.has_value();
  if(key == edit::kClearcoat)
    return m.specular2Texture.image.has_value();
  if(key == edit::kClearcoatRoughness)
    return m.specular2RoughnessTexture.image.has_value();
  if(key == edit::kOpacity)
    return surface.facts && !surface.facts->maps.opacity.empty();
  return false;
}

std::string tipOf(const ValueDef& def, std::span<const SurfaceView> surfaces) {
  std::vector<std::string> parts;
  if(!def.tip.empty())
    parts.emplace_back(def.tip);
  if(!surfaces.empty()) {
    const SurfaceView& shown = surfaces.front();
    if(def.key == edit::kColor && shown.material->baseColorTexture.image)
      parts.emplace_back("Tints the base map: white leaves the map as painted");
    if(isFactor(shown, def.key))
      parts.push_back(std::format("Multiplies the {} map: 1 leaves the map as painted", mapOf(def.key)));
    if(isMixed(surfaces, def.key))
      parts.emplace_back("Shows the first surface's value. These surfaces differ: a change sets them all to it");
  }
  if(const scene::EditKey* key = scene::findEditKey(def.key); key && !key->drawn)
    parts.emplace_back("Kept and saved with the scene: this renderer doesn't draw it yet");
  std::string out;
  for(const std::string& part : parts)
    out += (out.empty() ? "" : ". ") + part;
  return out;
}

std::vector<ValueChange> valuesReset() {
  std::vector<ValueChange> out;
  for(const std::string_view key : kResetKeys)
    out.emplace_back(std::string(key), std::nullopt);
  return out;
}

std::span<const Look> looks() {
  return lookTable();
}

std::vector<ValueChange> lookValues(const Look& look) {
  std::vector<ValueChange> out;
  for(const std::string_view key : kLookKeys) {
    const auto set = std::ranges::find(look.values, key, [](const auto& v) { return v.first; });
    out.emplace_back(std::string(key), set == look.values.end() ? std::nullopt : std::optional(set->second));
  }
  if(!isMetalLook(look.key))
    out.emplace_back(std::string(edit::kMetal), std::nullopt);
  return out;
}

std::optional<std::string_view> lookOf(const SurfaceView& surface) {
  if(!surface.edits)
    return std::nullopt;
  for(const Look& look : lookTable()) {
    const bool shows = std::ranges::all_of(kLookKeys, [&](std::string_view key) {
      const auto              set    = std::ranges::find(look.values, key, [](const auto& v) { return v.first; });
      const scene::EditValue* edited = surface.edits->find(key);
      return set == look.values.end() ? edited == nullptr : edited != nullptr && near(*edited, set->second);
    });
    if(shows)
      return look.key;
  }
  return std::nullopt;
}

bool isMetalLook(std::string_view look) {
  return std::ranges::contains(kMetalLooks, look);
}

std::span<const MetalChoice> metalChoices() {
  return kMetals;
}

std::vector<ValueChange> metalValues(const MetalChoice* metal) {
  if(!metal)
    return {{std::string(edit::kMetal), std::nullopt}};
  return {{std::string(edit::kMetal), scene::EditValue(std::string(metal->key))}, {std::string(edit::kColor), std::nullopt}};
}

std::optional<std::string_view> metalOf(const SurfaceView& surface) {
  const auto metal = surface.edits ? surface.edits->text(edit::kMetal) : std::nullopt;
  if(!metal)
    return std::nullopt;
  const auto found = std::ranges::find(kMetals, *metal, &MetalChoice::key);
  return found == std::end(kMetals) ? std::nullopt : std::optional(found->key);
}

std::string_view kindLabel(SurfaceKind kind) {
  switch(kind) {
    case SurfaceKind::Skin:
      return "Skin";
    case SurfaceKind::Cornea:
      return "Cornea";
    case SurfaceKind::Eye:
      return "Eye";
    case SurfaceKind::Lashes:
      return "Lashes";
    case SurfaceKind::Nails:
      return "Nails";
    case SurfaceKind::Teeth:
      return "Teeth";
    case SurfaceKind::Mouth:
      return "Mouth";
    case SurfaceKind::Hair:
      return "Hair";
    case SurfaceKind::Other:
      break;
  }
  return "Material";
}

PresetPart presetPartOf(std::string_view path, std::string_view type) {
  const auto lower = [](std::string_view text) {
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
    std::ranges::replace(out, '\\', '/');
    return out;
  };
  const std::string kind = lower(type), where = lower(path);
  // a shader goes on the surface picked, as DAZ's goes on the surfaces selected
  if(kind.contains(kShaderType) || where.starts_with(kShaderFolder))
    return PresetPart::Shader;
  // makeup and tattoos by the name, which the surfaces can't tell from skin; eyes by their folder
  static const std::regex tattoo("tattoo"),
      makeup("make-?up|lipstick|blush|eyeliner|eye ?shadow|mascara|(^|[^a-z])mu([^a-z]|$)"), brows("eyebrow"),
      eyes("/eyes|eye colou?rs?|iris");
  const std::string blob = where + ' ' + kind;
  if(std::regex_search(blob, tattoo))
    return PresetPart::Tattoo;
  if(std::regex_search(blob, makeup))
    return PresetPart::Makeup;
  if(std::regex_search(blob, brows))
    return PresetPart::Any;
  if(std::regex_search(blob, eyes))
    return PresetPart::Eyes;
  return PresetPart::Any;
}

std::string surfaceLabel(std::string_view name) {
  if(name.empty())
    return "(unnamed)";
  static const std::regex side("\\b(Left|Right)\\b");
  std::smatch             found;
  const std::string       text(name);
  if(!std::regex_search(text, found, side))
    return text;
  std::string lower = found.str();
  std::ranges::transform(lower, lower.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  return found.prefix().str() + std::format("{} (figure's {})", found.str(), lower) + found.suffix().str();
}

}  // namespace fv::app
