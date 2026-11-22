#include "engine/io/scene_materials.hpp"

#include "engine/scene/color.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <map>

namespace fv::io::materials {

namespace {
// "#rrggbb": the hash, then two hex digits a channel
constexpr size_t kHexColorLength = 7;
constexpr int    kHexBase        = 16;
constexpr int    kHexDigits      = 6;
// a float's shortest decimal fits in this; a double holds every whole number below this exactly
constexpr size_t kFloatChars = 32;
constexpr double kExactWhole = 9007199254740992.0;
// where a prop's materials are kept, and what each material's record holds
constexpr char kFigure[]    = "figure";
constexpr char kModel[]     = "model";
constexpr char kMaterials[] = "materials";
constexpr char kEdits[]     = "edits";
// a figure's presets, as the old app's sceneFile.ts names them
constexpr char kPresets[]     = "materialPresets";
constexpr char kPresetsOver[] = "materialPresetsOver";
constexpr char kSkin[]        = "skin";
constexpr char kEyes[]        = "eyes";
constexpr char kMakeup[]      = "makeup";
constexpr char kTattoos[]     = "tattoos";
constexpr char kShaders[]     = "shaders";
// a tattoo's and a shader's fields: its preset's library path, shown, its opacity; a shader's options
constexpr char kRel[]     = "rel";
constexpr char kOn[]      = "on";
constexpr char kOpacity[] = "opacity";
constexpr char kOptions[] = "options";

using EditList = std::vector<std::pair<std::string, scene::MaterialEdits>>;

const Json* member(const Json& object, std::string_view key) {
  if(!object.is_object())
    return nullptr;
  const auto found = object.find(key);
  return found == object.end() ? nullptr : &*found;
}

std::string stringOf(const Json* value) {
  return value && value->is_string() ? value->get<std::string>() : std::string();
}

// The shortest decimal that reads back as `value`, a whole one as a whole number (as the old app's
// JSON.stringify wrote them, and scene_file.cpp's numberJson)
Json numberJson(float value) {
  if(!std::isfinite(value))
    return nullptr;
  char       text[kFloatChars];
  const auto written  = std::to_chars(text, text + kFloatChars, value);
  double     shortest = 0.0;
  std::from_chars(text, written.ptr, shortest);
  if(shortest == std::trunc(shortest) && std::abs(shortest) < kExactWhole)
    return int64_t(shortest);
  return shortest;
}

// An edit's value as the file has it, as its key takes it; none for one of another kind
std::optional<scene::EditValue> valueOf(const scene::EditKey& key, const Json& value) {
  switch(key.type) {
    case scene::EditType::Number:
      if(value.is_number() && std::abs(value.get<double>()) <= double(std::numeric_limits<float>::max()))
        return float(value.get<double>());
      return std::nullopt;
    case scene::EditType::Switch:
      return value.is_boolean() ? std::optional<scene::EditValue>(value.get<bool>()) : std::nullopt;
    case scene::EditType::Text:
      return value.is_string() ? std::optional<scene::EditValue>(value.get<std::string>()) : std::nullopt;
    case scene::EditType::Color: {
      const std::string hex = value.is_string() ? value.get<std::string>() : std::string();
      uint32_t          rgb = 0;
      if(hex.size() != kHexColorLength || hex[0] != '#')
        return std::nullopt;
      const auto [end, error] = std::from_chars(hex.data() + 1, hex.data() + hex.size(), rgb, kHexBase);
      if(error != std::errc() || end != hex.data() + hex.size())
        return std::nullopt;
      return scene::linearFromSrgb(rgb);
    }
  }
  return std::nullopt;
}

Json jsonOf(const scene::EditValue& value) {
  if(const float* number = std::get_if<float>(&value))
    return numberJson(*number);
  if(const bool* flag = std::get_if<bool>(&value))
    return *flag;
  if(const std::string* text = std::get_if<std::string>(&value))
    return *text;
  return std::format("#{:0{}x}", scene::srgbFromLinear(std::get<glm::vec3>(value)), kHexDigits);
}

// A material's edits from its record's `edits`: null is an edit taken off, which isn't one
scene::MaterialEdits editsOf(const Json& record, const std::string& material, std::vector<std::string>& notes) {
  scene::MaterialEdits out;
  const Json*          edits = member(record, kEdits);
  if(!edits || !edits->is_object())
    return out;
  for(const auto& [name, value] : edits->items()) {
    if(value.is_null())
      continue;
    const scene::EditKey* key = scene::findEditKey(name);
    if(!key) {
      notes.push_back(std::format("its material {}'s edit {} isn't one this app knows: it is kept as it is", material, name));
      continue;
    }
    const auto  taken = valueOf(*key, value);
    std::string error = taken ? out.set(name, taken) : std::format("{} isn't one of its values", name);
    if(!error.empty())
      notes.push_back(std::format("its material {}: {}", material, error));
  }
  return out;
}

EditList listOf(const Json* materials, std::vector<std::string>& notes) {
  EditList out;
  if(materials && materials->is_object())
    for(const auto& [key, record] : materials->items())
      if(scene::MaterialEdits edits = editsOf(record, key, notes); !edits.empty())
        out.emplace_back(key, std::move(edits));
  return out;
}

// "skin": a path is chosen, null its own, anything else never chosen
std::optional<std::string> choiceOf(const Json& figure, const char* key) {
  const Json* value = member(figure, key);
  if(!value)
    return std::nullopt;
  if(value->is_null())
    return std::string();
  if(value->is_string())
    return value->get<std::string>();
  return std::nullopt;
}

std::vector<std::string> pathsOf(const Json* list) {
  std::vector<std::string> out;
  if(list && list->is_array())
    for(const Json& path : *list)
      if(std::string rel = stringOf(&path); !rel.empty())
        out.push_back(std::move(rel));
  return out;
}

scene::MaterialChoices choicesOf(const Json& figure) {
  scene::MaterialChoices out;
  out.presets     = pathsOf(member(figure, kPresets));
  out.presetsOver = pathsOf(member(figure, kPresetsOver));
  out.skin        = choiceOf(figure, kSkin);
  out.eyes        = choiceOf(figure, kEyes);
  out.makeup      = choiceOf(figure, kMakeup);
  if(const Json* tattoos = member(figure, kTattoos); tattoos && tattoos->is_array())
    for(const Json& tattoo : *tattoos) {
      std::string rel = stringOf(member(tattoo, kRel));
      if(rel.empty())
        continue;
      const Json* on      = member(tattoo, kOn);
      const Json* opacity = member(tattoo, kOpacity);
      out.tattoos.push_back({.rel = std::move(rel),
                             .on  = !on || !on->is_boolean() || on->get<bool>(),
                             .opacity = opacity && opacity->is_number() ? std::clamp(opacity->get<float>(), 0.0f, 1.0f) : 1.0f});
    }
  if(const Json* shaders = member(figure, kShaders); shaders && shaders->is_object())
    for(const auto& [key, chosen] : shaders->items())
      if(chosen.is_object())
        out.shaders.emplace_back(key, scene::MaterialChoices::Shader{.rel     = stringOf(member(chosen, kRel)),
                                                                     .options = pathsOf(member(chosen, kOptions))});
  return out;
}

// The edits as a map, so two lists in other orders compare alike
std::map<std::string, scene::MaterialEdits> byKey(const EditList& list) {
  return {list.begin(), list.end()};
}

// `list` over the file's `materials`: each material's record keeps what isn't an edit this app knows
void writeList(const EditList& list, Json& materials) {
  const auto               now = byKey(list);
  Json                     out = Json::object();
  std::vector<std::string> unread;
  if(materials.is_object())
    for(const auto& [key, had] : materials.items()) {
      const auto found = now.find(key);
      if(found != now.end() && editsOf(had, key, unread) == found->second) {
        out[key] = had;  // as it was, its keys in their order
        continue;
      }
      Json record = had.is_object() ? had : Json::object();
      Json edits  = record.contains(kEdits) && record[kEdits].is_object() ? record[kEdits] : Json::object();
      for(auto it = edits.begin(); it != edits.end();)
        it = scene::findEditKey(it.key()) ? edits.erase(it) : std::next(it);
      if(found != now.end())
        for(const auto& [name, value] : found->second.values())
          edits[name] = jsonOf(value);
      if(edits.empty())
        record.erase(kEdits);
      else
        record[kEdits] = std::move(edits);
      if(!record.empty())
        out[key] = std::move(record);
    }
  for(const auto& [key, edits] : list) {
    if(out.contains(key))
      continue;
    Json values = Json::object();
    for(const auto& [name, value] : edits.values())
      values[name] = jsonOf(value);
    out[key][kEdits] = std::move(values);
  }
  materials = std::move(out);
}

void writeChoice(Json& figure, const char* key, const std::optional<std::string>& choice) {
  if(!choice)
    figure.erase(key);
  else
    figure[key] = choice->empty() ? Json(nullptr) : Json(*choice);
}

void writeChoices(const scene::MaterialChoices& choices, Json& figure) {
  figure[kPresets] = choices.presets;
  if(choices.presetsOver.empty())
    figure.erase(kPresetsOver);
  else
    figure[kPresetsOver] = choices.presetsOver;
  writeChoice(figure, kSkin, choices.skin);
  writeChoice(figure, kEyes, choices.eyes);
  writeChoice(figure, kMakeup, choices.makeup);
  // each tattoo and shader over its entry of before (a tattoo's of its preset, a shader's of its
  // surface), so what this app doesn't read of one stays
  if(choices.tattoos.empty())
    figure.erase(kTattoos);
  else {
    const Json*       had = member(figure, kTattoos);
    std::vector<bool> taken(had && had->is_array() ? had->size() : 0, false);
    Json              tattoos = Json::array();
    for(const scene::MaterialChoices::Tattoo& tattoo : choices.tattoos) {
      Json entry = Json::object();
      for(size_t e = 0; e < taken.size(); ++e)
        if(!taken[e] && (*had)[e].is_object() && stringOf(member((*had)[e], kRel)) == tattoo.rel) {
          entry    = (*had)[e];
          taken[e] = true;
          break;
        }
      entry[kRel]     = tattoo.rel;
      entry[kOn]      = tattoo.on;
      entry[kOpacity] = numberJson(tattoo.opacity);
      tattoos.push_back(std::move(entry));
    }
    figure[kTattoos] = std::move(tattoos);
  }
  if(choices.shaders.empty())
    figure.erase(kShaders);
  else {
    const Json* had     = member(figure, kShaders);
    Json        shaders = Json::object();
    for(const auto& [key, shader] : choices.shaders) {
      const Json* was   = had ? member(*had, key) : nullptr;
      Json        entry = was && was->is_object() ? *was : Json::object();
      entry[kRel]       = shader.rel;
      entry[kOptions]   = shader.options;
      shaders[key]      = std::move(entry);
    }
    figure[kShaders] = std::move(shaders);
  }
}
}  // namespace

void read(const Json& record, SceneProp& prop, std::vector<std::string>& notes) {
  std::vector<std::string> said;
  if(prop.kind == SceneProp::Kind::Daz) {
    if(const Json* figure = member(record, kFigure)) {
      prop.materials = listOf(member(*figure, kMaterials), said);
      prop.choices   = choicesOf(*figure);
    }
  } else if(prop.kind == SceneProp::Kind::Model) {
    if(const Json* model = member(record, kModel))
      prop.materials = listOf(member(*model, kMaterials), said);
  }
  for(std::string& note : said)
    notes.push_back(std::format("{}: {}", prop.name, note));
}

void write(const SceneProp& prop, Json& record) {
  const bool daz = prop.kind == SceneProp::Kind::Daz;
  if((!daz && prop.kind != SceneProp::Kind::Model) || prop.keepMaterials)
    return;
  SceneProp                was{.kind = prop.kind};
  std::vector<std::string> unread;
  read(record, was, unread);
  const bool editsChanged = byKey(was.materials) != byKey(prop.materials);
  // a worn item's colour is its `worn` entry's (scene_worn.cpp), never read here
  scene::MaterialChoices now = prop.choices;
  now.colors.clear();
  const bool choicesChanged = daz && was.choices != now;
  if(!editsChanged && !choicesChanged)
    return;
  if(!record.is_object())
    record = Json::object();
  Json& holder = record[daz ? kFigure : kModel];
  if(!holder.is_object())
    holder = Json::object();
  if(editsChanged)
    writeList(prop.materials, holder[kMaterials]);
  if(choicesChanged)
    writeChoices(now, holder);
}

}  // namespace fv::io::materials
