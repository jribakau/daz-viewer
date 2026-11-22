#include "engine/scene/material_edits.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <unordered_map>

namespace fv::scene {

namespace {
// The old renderer's ranges past a unit's (figure/materials/edits_json.cpp kNumbers), each a slider's
// end in the old app or the furthest a value could be typed: what a file's value is taken within
constexpr float kMostNormalStrength    = 3.0f;     // three times the map's relief
constexpr float kMostBumpStrength      = 2.0f;     // twice DAZ's bump
constexpr float kMostDetail            = 2.0f;     // a micro relief's or a fabric's normal, twice its own
constexpr float kMostEmissiveIntensity = 1000.0f;  // a lamp's surface, a thousand times its colour
constexpr float kLeastScatterScale     = 0.1f;     // times measured skin's scatter distance
constexpr float kMostScatterScale      = 4.0f;
constexpr float kLeastTiles            = 0.01f;  // a map's tiles across a surface's UVs, times its own
constexpr float kMostTiles             = 100.0f;
constexpr float kMostOffset            = 10.0f;   // UV units either way
constexpr float kFullTurn              = 360.0f;  // degrees either way
constexpr float kLeastFabricScale      = 0.1f;    // a fabric's weave, times its natural size
constexpr float kMostFabricScale       = 10.0f;

using Type = EditType;
// The Material tab's order: what a surface is made of, its highlights, its opacity, its glow, then what
// its figure's sections and the Wardrobe tab set
constexpr EditKey kKeys[] = {
    {.name = edit::kColor, .type = Type::Color, .drawn = true},
    {.name = edit::kRoughness, .drawn = true},
    {.name = edit::kMetalness, .drawn = true},
    {.name = edit::kNormalStrength, .hi = kMostNormalStrength, .drawn = true},
    {.name = edit::kBumpStrength, .hi = kMostBumpStrength},
    {.name = edit::kMicroDetail, .hi = kMostDetail, .figureOnly = true},
    {.name = edit::kSweat, .figureOnly = true},
    {.name = edit::kSpecular, .drawn = true},
    {.name = edit::kClearcoat, .drawn = true},
    {.name = edit::kClearcoatRoughness, .drawn = true},
    {.name = edit::kSheenColor, .type = Type::Color},
    {.name = edit::kSheenRoughness},
    {.name = edit::kOpacity, .drawn = true},
    {.name = edit::kAlphaMode, .type = Type::Text, .drawn = true},
    {.name = edit::kDoubleSided, .type = Type::Switch},
    {.name = edit::kEmissive, .type = Type::Color, .drawn = true},
    {.name = edit::kEmissiveIntensity, .hi = kMostEmissiveIntensity, .drawn = true},
    {.name = edit::kMetal, .type = Type::Text, .drawn = true},
    {.name = edit::kIrisColor, .type = Type::Color, .figureOnly = true},
    {.name = edit::kIrisStrength, .figureOnly = true},
    {.name = edit::kScleraColor, .type = Type::Color, .figureOnly = true},
    {.name = edit::kRecolor, .type = Type::Color, .drawn = true, .figureOnly = true},
    {.name = edit::kRecolorStrength, .drawn = true, .figureOnly = true},
    {.name = edit::kTone, .type = Type::Color, .figureOnly = true},
    {.name = edit::kToneStrength, .figureOnly = true},
    {.name = edit::kMakeupColor, .type = Type::Color, .figureOnly = true},
    {.name = edit::kMakeupWeight, .figureOnly = true},
    {.name = edit::kScatterScale, .lo = kLeastScatterScale, .hi = kMostScatterScale, .figureOnly = true},
    {.name = edit::kBaseMap, .type = Type::Text, .drawn = true, .figureOnly = true},
    {.name = edit::kOpacityMap, .type = Type::Text, .drawn = true, .figureOnly = true},
    {.name = edit::kNormalMap, .type = Type::Text, .drawn = true, .figureOnly = true},
    {.name = edit::kBumpMap, .type = Type::Text, .figureOnly = true},
    {.name = edit::kRoughnessMap, .type = Type::Text, .figureOnly = true},
    {.name = edit::kUvScaleU, .lo = kLeastTiles, .hi = kMostTiles, .drawn = true, .figureOnly = true},
    {.name = edit::kUvScaleV, .lo = kLeastTiles, .hi = kMostTiles, .drawn = true, .figureOnly = true},
    {.name = edit::kUvOffsetU, .lo = -kMostOffset, .hi = kMostOffset, .drawn = true, .figureOnly = true},
    {.name = edit::kUvOffsetV, .lo = -kMostOffset, .hi = kMostOffset, .drawn = true, .figureOnly = true},
    {.name = edit::kUvRotation, .lo = -kFullTurn, .hi = kFullTurn, .drawn = true, .figureOnly = true},
    {.name = edit::kFabric, .type = Type::Text, .figureOnly = true},
    {.name = edit::kFabricScale, .lo = kLeastFabricScale, .hi = kMostFabricScale, .figureOnly = true},
    {.name = edit::kFabricStrength, .hi = kMostDetail, .figureOnly = true},
};

constexpr std::string_view kMapKeys[] = {edit::kBaseMap, edit::kOpacityMap, edit::kNormalMap, edit::kBumpMap, edit::kRoughnessMap};
// what a DAZ surface is lowered again for: its maps swapped, and a tint baked into its colour's
constexpr std::string_view kRemadeKeys[] = {edit::kBaseMap,        edit::kOpacityMap,   edit::kNormalMap,
                                            edit::kBumpMap,        edit::kRoughnessMap, edit::kRecolor,
                                            edit::kRecolorStrength};
constexpr std::string_view kAlphaModes[] = {edit::kOpaque, edit::kCutout, edit::kHash, edit::kBlend};
constexpr std::string_view kUvKeys[] = {edit::kUvScaleU, edit::kUvScaleV, edit::kUvOffsetU, edit::kUvOffsetV, edit::kUvRotation};
// what a layered image's path starts with (daz::kLayeredImage): no map an edit names
constexpr std::string_view kLayered = "layered:";

// python utils/metal_edge_tints.py, as the old renderer's table has them (linear f0, then the edge tint)
constexpr Metal kMetals[] = {
    {"gold", {1.0000f, 0.7327f, 0.3659f}, {0.9847f, 1.0000f, 0.9804f}},
    {"silver", {0.9891f, 0.9841f, 0.9776f}, {0.9933f, 0.9945f, 0.9990f}},
    {"copper", {0.9216f, 0.6251f, 0.5208f}, {0.9812f, 0.9470f, 0.9455f}},
    {"brass", {0.9012f, 0.7828f, 0.4190f}, {0.9529f, 0.9783f, 1.0000f}},
    {"aluminium", {0.9067f, 0.9161f, 0.9226f}, {0.8891f, 0.9179f, 0.9477f}},
    {"chrome", {0.5496f, 0.5561f, 0.5537f}, {0.7418f, 0.7480f, 0.8150f}},
    {"iron", {0.5289f, 0.5136f, 0.4938f}, {0.7655f, 0.7669f, 0.8024f}},
    {"titanium", {0.6170f, 0.5799f, 0.5424f}, {0.7696f, 0.7901f, 0.8211f}},
};
// the old renderer's figure/materials/fabric.cpp's keys
constexpr std::string_view kFabrics[] = {"denim", "canvas", "linen", "knit", "satin", "corduroy", "leather"};

// A map as the library knows it, as the old app wrote one: "/Runtime/Textures/...", forward slashes;
// "" stays, no map. None for a path out of the library: a drive, a share, "..", a layered image.
std::optional<std::string> libraryRel(std::string rel) {
  std::ranges::replace(rel, '\\', '/');
  if(rel.empty())
    return rel;
  bool climbs = false;
  for(size_t from = 0; from <= rel.size();) {
    const size_t at = std::min(rel.find('/', from), rel.size());
    climbs          = climbs || rel.compare(from, at - from, "..") == 0;
    from            = at + 1;
  }
  if(rel.find(':') != std::string::npos || rel.starts_with("//") || climbs || rel.starts_with(kLayered))
    return std::nullopt;
  if(rel.front() != '/')
    rel.insert(rel.begin(), '/');
  return rel;
}

std::string textError(std::string_view key, const std::string& text) {
  if(key == edit::kAlphaMode) {
    if(std::ranges::contains(kAlphaModes, text))
      return {};
    return "alphaMode is opaque, cutout, hash or blend";
  }
  if(key == edit::kMetal) {
    if(text.empty() || findMetal(text))
      return {};
    std::string known;
    for(const Metal& metal : kMetals)
      known += std::format("{}{}", known.empty() ? "" : ", ", metal.key);
    return std::format("metal is one of {}, or \"\" for none", known);
  }
  if(key == edit::kFabric) {
    if(text.empty() || std::ranges::contains(kFabrics, text))
      return {};
    std::string known;
    for(const std::string_view fabric : kFabrics)
      known += std::format("{}{}", known.empty() ? "" : ", ", fabric);
    return std::format("fabric is one of {}, or \"\" for none", known);
  }
  return {};
}
}  // namespace

std::span<const EditKey> editKeys() {
  return kKeys;
}

const EditKey* findEditKey(std::string_view name) {
  const auto found = std::ranges::find(kKeys, name, &EditKey::name);
  return found == std::end(kKeys) ? nullptr : &*found;
}

bool isMapEdit(std::string_view key) {
  return std::ranges::contains(kMapKeys, key);
}

std::span<const std::string_view> mapEditKeys() {
  return kMapKeys;
}

std::span<const std::string_view> remadeEditKeys() {
  return kRemadeKeys;
}

std::string MaterialEdits::set(std::string_view key, const std::optional<EditValue>& value) {
  const EditKey* def = findEditKey(key);
  if(!def)
    return std::format("{} isn't a material value", key);
  if(!value) {
    if(const auto found = m_values.find(key); found != m_values.end())
      m_values.erase(found);
    return {};
  }
  EditValue taken = *value;
  switch(def->type) {
    case EditType::Number: {
      const float* number = std::get_if<float>(&taken);
      if(!number || !std::isfinite(*number))
        return std::format("{} must be a number", key);
      taken = std::clamp(*number, def->lo, def->hi);
      break;
    }
    case EditType::Switch:
      if(!std::holds_alternative<bool>(taken))
        return std::format("{} must be on or off", key);
      break;
    case EditType::Color: {
      const glm::vec3* color = std::get_if<glm::vec3>(&taken);
      if(!color || !std::isfinite(color->x) || !std::isfinite(color->y) || !std::isfinite(color->z))
        return std::format("{} must be a colour", key);
      taken = glm::clamp(*color, glm::vec3(0.0f), glm::vec3(1.0f));
      break;
    }
    case EditType::Text: {
      const std::string* text = std::get_if<std::string>(&taken);
      if(!text)
        return std::format("{} must be a text", key);
      if(isMapEdit(key)) {
        const auto rel = libraryRel(*text);
        if(!rel)
          return std::format("{} must be an image in the content library (\"/Runtime/Textures/...\"), not {}", key, *text);
        taken = *rel;
      } else if(std::string error = textError(key, *text); !error.empty())
        return error;
      break;
    }
  }
  m_values.insert_or_assign(std::string(key), std::move(taken));
  return {};
}

const EditValue* MaterialEdits::find(std::string_view key) const {
  const auto found = m_values.find(key);
  return found == m_values.end() ? nullptr : &found->second;
}

std::optional<float> MaterialEdits::number(std::string_view key) const {
  const EditValue* value = find(key);
  return value && std::holds_alternative<float>(*value) ? std::optional(std::get<float>(*value)) : std::nullopt;
}

std::optional<bool> MaterialEdits::flag(std::string_view key) const {
  const EditValue* value = find(key);
  return value && std::holds_alternative<bool>(*value) ? std::optional(std::get<bool>(*value)) : std::nullopt;
}

std::optional<std::string> MaterialEdits::text(std::string_view key) const {
  const EditValue* value = find(key);
  return value && std::holds_alternative<std::string>(*value) ? std::optional(std::get<std::string>(*value)) : std::nullopt;
}

std::optional<glm::vec3> MaterialEdits::color(std::string_view key) const {
  const EditValue* value = find(key);
  return value && std::holds_alternative<glm::vec3>(*value) ? std::optional(std::get<glm::vec3>(*value)) : std::nullopt;
}

MaterialEdits MaterialEdits::only(std::span<const std::string_view> keys) const {
  MaterialEdits out;
  for(const auto& [key, value] : m_values)
    if(std::ranges::contains(keys, std::string_view(key)))
      out.m_values.emplace(key, value);
  return out;
}

std::span<const Metal> metals() {
  return kMetals;
}

const Metal* findMetal(std::string_view key) {
  const auto found = std::ranges::find(kMetals, key, &Metal::key);
  return found == std::end(kMetals) ? nullptr : &*found;
}

std::span<const std::string_view> fabrics() {
  return kFabrics;
}

EmissiveSplit splitEmissive(const Material& material) {
  const float strength = material.emissiveStrength;
  if(!(strength > 0.0f) || !std::isfinite(strength))
    return {};  // none to split: a colour given goes on at 1
  // a colour past 1 (a material made by hand) is taken as setEmission takes one
  const glm::vec3 color     = glm::max(material.emissive / strength, glm::vec3(0.0f));
  const float     strongest = std::max({color.x, color.y, color.z});
  if(!(strongest > 1.0f))
    return {.color = color, .intensity = strength};
  return {.color = color / strongest, .intensity = strength * strongest};
}

void setEmission(Material& material, const glm::vec3& color, float strength) {
  const glm::vec3 colour    = glm::max(color, glm::vec3(0.0f));
  const float     strongest = std::max({colour.x, colour.y, colour.z});
  const float     past      = strongest > 1.0f ? strongest : 1.0f;
  material.emissiveStrength = strength * past;
  material.emissive         = colour / past * material.emissiveStrength;
}

void applyEdits(Material& material, const MaterialEdits& edits) {
  if(edits.empty())
    return;
  if(const auto color = edits.color(edit::kColor))
    material.baseColor = glm::vec4(*color, material.baseColor.w);
  else if(const auto metal = edits.text(edit::kMetal); metal && !material.baseColorTexture.image)
    if(const Metal* named = findMetal(*metal))
      material.baseColor = glm::vec4(named->f0, material.baseColor.w);
  if(const auto opacity = edits.number(edit::kOpacity)) {
    material.baseColor.w = *opacity;
    // or the slider would do nothing; an alpha mode edited has the last word
    if(*opacity < 1.0f && material.alpha == Material::Alpha::Opaque)
      material.alpha = Material::Alpha::Blend;
  }
  if(const auto mode = edits.text(edit::kAlphaMode))
    material.alpha = *mode == edit::kOpaque ? Material::Alpha::Opaque :
                     *mode == edit::kCutout ? Material::Alpha::Mask :
                                              Material::Alpha::Blend;
  if(const auto roughness = edits.number(edit::kRoughness))
    material.roughness = *roughness;
  if(const auto metalness = edits.number(edit::kMetalness))
    material.metallic = *metalness;
  if(const auto specular = edits.number(edit::kSpecular))
    material.specular = *specular;
  if(const auto strength = edits.number(edit::kNormalStrength); strength && material.normalTexture.image)
    material.normalScale = *strength;
  // a clear coat as the renderer's second, sharper reflection over the first
  if(const auto coat = edits.number(edit::kClearcoat))
    material.specular2 = *coat;
  if(const auto coatRoughness = edits.number(edit::kClearcoatRoughness))
    material.specular2Roughness = *coatRoughness;
  // its colour and its strength apart, as the old app's emissive and emissiveIntensity were
  if(edits.has(edit::kEmissive) || edits.has(edit::kEmissiveIntensity)) {
    const EmissiveSplit own = splitEmissive(material);
    setEmission(material, edits.color(edit::kEmissive).value_or(own.color),
                edits.number(edit::kEmissiveIntensity).value_or(own.intensity));
  }
  if(std::ranges::any_of(kUvKeys, [&](std::string_view key) { return edits.has(key); })) {
    const glm::vec2 tiles(edits.number(edit::kUvScaleU).value_or(1.0f), edits.number(edit::kUvScaleV).value_or(1.0f));
    const glm::vec2 offset(edits.number(edit::kUvOffsetU).value_or(0.0f), edits.number(edit::kUvOffsetV).value_or(0.0f));
    const float turn = glm::radians(edits.number(edit::kUvRotation).value_or(0.0f));
    for(TextureRef* texture : material.textures()) {
      texture->scale *= tiles;
      texture->rotation += turn;
      texture->offset += offset;
    }
  }
}

std::vector<std::string> nameKeys(std::span<const std::string> names) {
  std::vector<std::string>                keys;
  std::unordered_map<std::string, size_t> seen;
  keys.reserve(names.size());
  for(size_t i = 0; i < names.size(); ++i) {
    std::string  name = names[i].empty() ? std::format("Material-{}", i) : names[i];
    const size_t n    = seen[name]++;
    keys.push_back(n == 0 ? std::move(name) : std::format("{}#{}", name, n));
  }
  return keys;
}

std::vector<std::string> materialKeys(std::span<const Material> materials) {
  std::vector<std::string> names;
  names.reserve(materials.size());
  for(const Material& material : materials)
    names.push_back(material.name);
  return nameKeys(names);
}

}  // namespace fv::scene
