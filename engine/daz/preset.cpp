#include "engine/daz/preset.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <utility>

namespace fv::daz {

namespace {
// what a url's head is for the item selected, and the end of a link of a chain of nodes
constexpr std::string_view kSelection = "name://@selection";
constexpr std::string_view kNamed     = "name://";
constexpr char             kLinkEnd   = ':';
// where a url's surface starts, and where its property does
constexpr std::string_view kMaterials = "materials/";
// a setting of the surfaces selected, which names none: "materials:?…"
constexpr std::string_view kSelectedMaterials = "materials:";
constexpr std::string_view kProperty          = ":?";
// a channel of an extra block, as a property names it, and the parts of a channel a preset sets
constexpr std::string_view kExtraChannel = "extra/studio_material_channels/channels/";
constexpr std::string_view kValue        = "value";
constexpr std::string_view kImage        = "image";
constexpr std::string_view kImageFile    = "image_file";
// a shader block's prefix; Iray Uber's; a brick's, which says which brick only by its url
constexpr std::string_view kShaderBlock = "studio/material/";
constexpr std::string_view kUber        = "studio/material/uber_iray";
constexpr std::string_view kBrick       = "studio/material/daz_brick";
// what names the bricks this renderer draws (shaderOf's, a brick's definition): PBRSkin, a hair's
constexpr std::string_view kPbrSkin    = "pbrskin";
constexpr std::string_view kHairShader = "hair";

// The innermost node of a chain ("name://@selection/Genesis9:/Genesis9Eyes:" is Genesis9Eyes); empty
// for the selection alone
std::string innermost(std::string_view chain) {
  if(chain.starts_with(kSelection))
    chain.remove_prefix(kSelection.size());
  std::string last;
  while(!chain.empty()) {
    const size_t     slash = chain.find('/');
    std::string_view link  = chain.substr(0, slash);
    chain                  = slash == std::string_view::npos ? std::string_view() : chain.substr(slash + 1);
    while(!link.empty() && link.back() == kLinkEnd)
      link.remove_suffix(1);
    if(!link.empty())
      last = decodeUri(link);
  }
  return last;
}

// Whether a surface of shader `from` becomes another when a whole material of `to` goes on: not when
// either says none, nor between a brick that doesn't say which and one that does
bool otherShader(std::string_view from, std::string_view to) {
  if(from.empty() || to.empty() || from == to)
    return false;
  const bool bricks = from != kUber && to != kUber;
  return !(bricks && (from == kBrick || to == kBrick));
}

// How a surface's name stands for a preset's: as it is; as the surfaces it was split into ("Eyelashes"
// for Eyelashes Upper and Eyelashes Lower); after a product's prefix ("Base" for FE Base)
enum class Naming { Same, Split, Prefixed };
constexpr Naming kNamings[] = {Naming::Same, Naming::Split, Naming::Prefixed};
constexpr char   kWordGap   = ' ';

bool names(Naming naming, std::string_view group, std::string_view name) {
  if(naming == Naming::Same)
    return group == name;
  if(group.size() <= name.size())
    return false;
  if(naming == Naming::Split)
    return group.starts_with(name) && group[name.size()] == kWordGap;
  return group.ends_with(name) && group[group.size() - name.size() - 1] == kWordGap;
}

// The surfaces `name` stands for among those `among` lets through, by the closest naming any has
std::vector<Surface*> named(std::span<Surface> surfaces, std::string_view name, const std::function<bool(const Surface&)>& among) {
  std::vector<Surface*> out;
  for(const Naming naming : kNamings) {
    for(Surface& surface : surfaces)
      if(among(surface) && names(naming, surface.group, name))
        out.push_back(&surface);
    if(!out.empty())
      break;
  }
  return out;
}

// A property a preset sets, in the file's order
struct Setting {
  std::string      channel;  // an extra block's channel id, or a top-level field's ("diffuse")
  std::string_view part;     // kValue, kImage or kImageFile
  Element          value;
};

// What a preset sets on a surface of a node
struct Target {
  std::string          node;  // empty: the selection
  std::string          surface;
  std::vector<Setting> settings;
  size_t               values = 0;  // settings of a value
};

// The preset's settings, by the surface of the node they're for, in the order the file first names them
std::vector<Target> targetsOf(Element scene) {
  // its scene's nodes, each the innermost of the chain its url names
  std::map<std::string, std::string, std::less<>> nodes;
  simdjson::dom::array                            list;
  if(const auto held = member(scene, "nodes"); held && held->get_array().get(list) == simdjson::SUCCESS)
    for(const Element node : list)
      nodes.emplace(std::string(textOf(node, "id")), innermost(textOf(node, "url")));

  std::vector<Target>                                   out;
  std::map<std::pair<std::string, std::string>, size_t> at;
  simdjson::dom::array                                  animations;
  if(const auto held = member(scene, "animations"); !held || held->get_array().get(animations) != simdjson::SUCCESS)
    return out;
  for(const Element animation : animations) {
    // <node>#materials/<surface>:?<channel>/<part>
    const std::string_view url  = textOf(animation, "url");
    const size_t           hash = url.find('#');
    if(hash == std::string_view::npos)
      continue;
    // "materials/<surface>:?…", or "materials:?…" for the surfaces selected (a shader preset's: no surface)
    std::string_view rest = url.substr(hash + 1);
    if(rest.starts_with(kMaterials))
      rest.remove_prefix(kMaterials.size());
    else if(rest.starts_with(kSelectedMaterials))
      rest.remove_prefix(kSelectedMaterials.size() - 1);  // its colon is the property's
    else
      continue;
    const size_t property = rest.find(kProperty);
    if(property == std::string_view::npos)
      continue;
    std::string_view path = rest.substr(property + kProperty.size());
    if(path.starts_with(kExtraChannel))
      path.remove_prefix(kExtraChannel.size());
    const size_t slash = path.find('/');
    if(slash == std::string_view::npos)
      continue;  // a UV set
    const std::string_view part = path.substr(slash + 1);
    if(part != kValue && part != kImage && part != kImageFile)
      continue;  // a map's tiling, its grey's mode

    // its value: the last key's, each [time, value]
    simdjson::dom::array keys, key;
    if(const auto held = member(animation, "keys"); !held || held->get_array().get(keys) != simdjson::SUCCESS || keys.size() == 0)
      continue;
    if(keys.at(keys.size() - 1).get_array().get(key) != simdjson::SUCCESS || key.size() < 2)
      continue;

    const std::string_view head = url.substr(0, hash);
    std::string            node;
    if(head.starts_with(kNamed))
      node = innermost(head);
    else {
      std::string id    = decodeUri(head);
      const auto  found = nodes.find(id);
      node              = found == nodes.end() ? std::move(id) : found->second;
    }
    std::string surface      = decodeUri(rest.substr(0, property));
    const auto [slot, added] = at.try_emplace({node, surface}, out.size());
    if(added)
      out.push_back({.node = std::move(node), .surface = std::move(surface)});
    Target& target = out[slot->second];
    target.settings.push_back({.channel = decodeUri(path.substr(0, slash)), .part = part, .value = key.at(1).value_unsafe()});
    if(part == kValue)
      ++target.values;
  }
  return out;
}

// Whether a setting sets something: a value, or an image (not one taken off)
bool setsSomething(const Setting& setting) {
  std::string_view text;
  if(setting.part == kValue)
    return true;
  return !setting.value.is_null() && setting.value.get_string().get(text) == simdjson::SUCCESS && !text.empty();
}

// Whether the renderer draws the shader a shader preset's material is (shaderOf): Iray Uber, PBRSkin,
// a hair brick, or one that says none
bool drawnShader(std::string_view shader) {
  const auto has = [&](std::string_view part) {
    return !std::ranges::search(shader, part, [](char a, char b) {
              return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
            }).empty();
  };
  return shader.empty() || shader == kUber || has(kPbrSkin) || has(kHairShader);
}

// One setting on a surface's channels; `stray`: the preset is another item's, and keeps the maps it
// would take off
void apply(const Setting& setting, Channels& channels, const DsonFile& preset, bool stray) {
  std::string_view text;
  if(setting.part == kValue)
    channels.set(setting.channel, setting.value);
  else if(setting.value.is_null() || (setting.value.get_string().get(text) == simdjson::SUCCESS && text.empty())) {
    if(!stray)
      channels.setImage(setting.channel, std::nullopt);
  } else if(setting.value.get_string().get(text) == simdjson::SUCCESS) {
    if(setting.part == kImageFile)
      channels.setImage(setting.channel, libraryPath(text));
    else if(auto path = libraryImage(text, preset))
      channels.setImage(setting.channel, std::move(path));
  }
}
}  // namespace

std::string shaderOf(Element material) {
  simdjson::dom::array extras;
  std::string_view     type;
  if(const auto extra = member(material, "extra"); extra && extra->get_array().get(extras) == simdjson::SUCCESS)
    for(const Element block : extras)
      if(textOf(block, "type").starts_with(kShaderBlock)) {
        type = textOf(block, "type");
        break;
      }
  // a brick says which it is by the definition it names in another file
  const std::string_view url  = textOf(material, "url");
  const size_t           hash = url.find('#');
  if(type == kBrick && hash != std::string_view::npos && hash > 0)
    return decodeUri(url.substr(hash + 1));
  return std::string(type);
}

PresetResult applyPreset(AssetStore& store, const DsonFile& preset, std::span<Surface> surfaces, uint32_t selection, bool anyShader) {
  PresetResult out;
  const auto   scene = member(preset.root(), "scene");
  if(!scene)
    return out;
  // its scene's materials, by the surfaces they're for: the shader a whole material is
  std::map<std::string, Element, std::less<>> materials;
  simdjson::dom::array                        list;
  if(const auto held = member(*scene, "materials"); held && held->get_array().get(list) == simdjson::SUCCESS)
    for(const Element material : list) {
      simdjson::dom::array groups;
      if(const auto named = member(material, "groups"); named && named->get_array().get(groups) == simdjson::SUCCESS)
        for(const Element group : groups) {
          std::string_view name;
          if(group.get_string().get(name) == simdjson::SUCCESS)
            materials.try_emplace(std::string(name), material);
        }
      else
        materials.try_emplace(std::string(), material);  // a shader preset's, for the surfaces selected
    }

  for(const Target& target : targetsOf(*scene)) {
    std::vector<Surface*> on;
    if(target.surface.empty()) {
      // the surfaces selected: the selection's of the preset's shader, so a hair's colour isn't its
      // scalp's; all the selection's where the preset names no shader
      const auto        own    = materials.find(std::string());
      const std::string shader = own == materials.end() ? std::string() : shaderOf(own->second);
      for(Surface& surface : surfaces)
        if(surface.item == selection && (anyShader || shader.empty() || surface.shader == shader))
          on.push_back(&surface);
    } else if(!target.node.empty())
      on = named(surfaces, target.surface, [&](const Surface& s) { return s.node == target.node; });
    const bool stray = on.empty() && !target.node.empty();
    if(on.empty() && !target.surface.empty())
      on = named(surfaces, target.surface, [&](const Surface& s) { return s.item == selection; });
    if(on.empty()) {
      out.missing.push_back(target.surface);
      continue;
    }

    // a whole material of another shader: the surface starts from it
    const auto material = materials.find(target.surface);
    const std::string shader = target.values >= kWholeMaterial && material != materials.end() ? shaderOf(material->second) : "";
    std::optional<Channels> whole;
    for(Surface* surface : on) {
      if(otherShader(surface->shader, shader)) {
        if(!whole) {
          whole.emplace();
          if(const auto ref = parseRef(textOf(material->second, "url"), preset.name()))
            if(const auto definition = store.resolve(*ref, "material_library"))
              whole->take(definition->entry, *definition->file);
          whole->take(material->second, preset);
        }
        surface->channels = *whole;
        surface->shader   = shader;
      }
      for(const Setting& setting : target.settings)
        apply(setting, surface->channels, preset, stray);
      if(const auto at = size_t(surface - surfaces.data()); !std::ranges::contains(out.surfaces, at))
        out.surfaces.push_back(at);
    }
    out.changed += on.size();
    out.mostValues = std::max(out.mostValues, target.values);
  }
  return out;
}

ShaderPreset shaderPresetOf(const DsonFile& preset) {
  const auto scene = member(preset.root(), "scene");
  if(!scene)
    return ShaderPreset::None;
  // its material for the surfaces picked: one that names no surface
  std::optional<Element> picked;
  simdjson::dom::array   list;
  if(const auto held = member(*scene, "materials"); held && held->get_array().get(list) == simdjson::SUCCESS)
    for(const Element material : list)
      if(!member(material, "groups")) {
        picked = material;
        break;
      }
  bool   forPicked = picked.has_value();
  size_t sets = 0, values = 0;
  for(const Target& target : targetsOf(*scene)) {
    if(!target.surface.empty())
      continue;
    forPicked = true;
    sets += size_t(std::ranges::count_if(target.settings, setsSomething));
    values = std::max(values, target.values);
  }
  if(!forPicked)
    return ShaderPreset::None;
  if(sets == 0)
    return ShaderPreset::NoValues;
  if(picked && !drawnShader(shaderOf(*picked)))
    return ShaderPreset::OtherShader;
  return values >= kWholeMaterial ? ShaderPreset::Whole : ShaderPreset::Option;
}

}  // namespace fv::daz
