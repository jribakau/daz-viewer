#include "engine/io/scene_worn.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <vector>

namespace fv::io::worn {

namespace {
// the record's part a DAZ figure's state is in, and its worn list
constexpr char kFigure[] = "figure";
constexpr char kWorn[]   = "worn";
// an entry's fields, in the order the old app wrote them
constexpr char kRel[]     = "rel";
constexpr char kVisible[] = "visible";
constexpr char kLabel[]   = "label";
constexpr char kId[]      = "id";
constexpr char kKey[]     = "key";
constexpr char kColor[]   = "color";

const Json* member(const Json& object, std::string_view key) {
  if(!object.is_object())
    return nullptr;
  const auto found = object.find(key);
  return found == object.end() ? nullptr : &*found;
}

std::string stringOf(const Json* value) {
  return value && value->is_string() ? value->get<std::string>() : std::string();
}

// A library path as two entries are told apart: forward slashes, no leading one, lower case
std::string relKey(std::string_view rel) {
  std::string key(rel);
  std::ranges::replace(key, '\\', '/');
  key.erase(0, key.find_first_not_of('/'));
  std::ranges::transform(key, key.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  return key;
}

// An entry as an item of the file's (SceneProp::Worn); none for one that names no file
std::optional<SceneProp::Worn> wornOf(const Json& entry) {
  const std::string rel = stringOf(member(entry, kRel));
  if(rel.empty())
    return std::nullopt;
  SceneProp::Worn worn{.asset = rel, .label = stringOf(member(entry, kLabel)), .key = stringOf(member(entry, kKey))};
  if(const Json* id = member(entry, kId); id && id->is_number_integer())
    worn.id = id->get<int64_t>();
  if(const Json* shown = member(entry, kVisible); shown && shown->is_boolean())
    worn.visible = shown->get<bool>();
  if(const Json* color = member(entry, kColor)) {
    if(color->is_null())
      worn.color = std::string();
    else if(color->is_string())
      worn.color = color->get<std::string>();
  }
  return worn;
}

// Whether the record's entry `had` is the item `worn`: of its key and file where both have a key (a key
// taken off is given again to what goes on next, which mustn't take the entry's fields it doesn't read:
// its cloth, how tight, its fit), else of its file and label
bool same(const Json& had, const SceneProp::Worn& worn) {
  const std::string key  = stringOf(member(had, kKey));
  const bool        file = relKey(stringOf(member(had, kRel))) == relKey(worn.asset);
  if(!key.empty() && !worn.key.empty())
    return key == worn.key && file;
  return file && stringOf(member(had, kLabel)) == worn.label;
}
}  // namespace
}  // namespace fv::io::worn

namespace fv::io {
std::string wornIdentity(const SceneProp::Worn& worn) {
  return worn.key.empty() ? std::format("{}|{}", worn::relKey(worn.asset), worn.label) : worn.key;
}
}  // namespace fv::io

namespace fv::io::worn {

void read(const Json& record, SceneProp& prop) {
  const Json* figure = member(record, kFigure);
  const Json* list   = figure ? member(*figure, kWorn) : nullptr;
  if(!list || !list->is_array())
    return;
  for(const Json& entry : *list)
    if(auto worn = entry.is_object() ? wornOf(entry) : std::nullopt)
      prop.worn.push_back(std::move(*worn));
}

void write(const SceneProp& prop, Json& record) {
  if(prop.kind != SceneProp::Kind::Daz || !prop.writesWorn)
    return;
  if(!record.is_object())
    record = Json::object();
  Json& figure = record[kFigure];
  if(!figure.is_object())
    figure = Json::object();
  const Json*         before = member(figure, kWorn);
  const size_t        had    = before && before->is_array() ? before->size() : 0;
  std::vector<bool>   taken(had, false);
  std::vector<size_t> from(prop.worn.size(), had);  // each item's entry; `had` for one put on since
  std::vector<Json>   entries;
  for(size_t w = 0; w < prop.worn.size(); ++w) {
    const SceneProp::Worn& worn = prop.worn[w];
    // over its entry, what this app doesn't read of it kept, its fields in their order
    Json entry = Json::object();
    for(size_t e = 0; e < had; ++e)
      if(!taken[e] && (*before)[e].is_object() && same((*before)[e], worn)) {
        entry    = (*before)[e];
        taken[e] = true;
        from[w]  = e;
        break;
      }
    entry[kRel]     = worn.asset;
    entry[kVisible] = worn.visible;
    entry[kLabel]   = worn.label;
    if(worn.id > 0)
      entry[kId] = worn.id;
    if(!worn.key.empty())
      entry[kKey] = worn.key;
    if(!worn.color)
      entry.erase(kColor);
    else
      entry[kColor] = worn.color->empty() ? Json(nullptr) : Json(*worn.color);
    entries.push_back(std::move(entry));
  }
  // those it couldn't put on, as they were and where they were: the old app wears the list in its order,
  // and its "#n" material keys count same-named materials in that order. What is worn keeps its order,
  // each item at the latest after the entry it came from; what was put on since goes last.
  Json   out  = Json::array();
  size_t next = 0;  // the next item to write
  for(size_t e = 0; e < had; ++e) {
    if(taken[e]) {
      const size_t through = size_t(std::ranges::find(from, e) - from.begin());
      for(; next <= through && next < entries.size(); ++next)
        out.push_back(std::move(entries[next]));
      continue;
    }
    if((*before)[e].is_object())
      if(const auto worn = wornOf((*before)[e]); worn && std::ranges::contains(prop.keptWorn, wornIdentity(*worn)))
        out.push_back((*before)[e]);
  }
  for(; next < entries.size(); ++next)
    out.push_back(std::move(entries[next]));
  figure[kWorn] = std::move(out);
}

}  // namespace fv::io::worn
