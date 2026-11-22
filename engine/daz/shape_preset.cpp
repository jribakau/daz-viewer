#include "engine/daz/shape_preset.hpp"

#include <array>
#include <format>
#include <optional>

namespace fv::daz {

namespace {
// what a preset's url names the figure it is put on by, another node by, and the two after its node
// and before its property
constexpr std::string_view kSelection = "name://@selection";
constexpr std::string_view kNamed     = "name://";
constexpr std::string_view kProperty  = ":?";
// what a property's path ends with, and a dial's property
constexpr std::string_view kValueSuffix = "/value";
constexpr std::string_view kDialValue   = "value";
// the motions and axes of a bone's channels, as a property names them ("rotation/x", "scale/general")
constexpr std::array<std::pair<std::string_view, Motion>, 3> kMotions = {
    {{"rotation", Motion::Rotation}, {"translation", Motion::Translation}, {"scale", Motion::Scale}}};
constexpr std::array<std::string_view, 4> kAxes = {"x", "y", "z", "general"};
// a key: its time, then its value
constexpr size_t kKeyTime  = 0;
constexpr size_t kKeyValue = 1;

// What an animation's url names: a bone of the figure's (none: its root) or one of its dials, and the property
struct Target {
  std::string bone;
  std::string modifier;
  std::string property;
};

std::optional<Target> targetOf(std::string_view url) {
  Target target;
  if(url.starts_with(kSelection)) {
    // "name://@selection/<bone>#<modifier>:?<property>", the bone and the modifier each there or not
    const std::string_view rest = url.substr(kSelection.size());
    const size_t           at   = rest.find(kProperty);
    if(at == std::string_view::npos)
      return std::nullopt;
    std::string_view head = rest.substr(0, at);
    target.property       = std::string(rest.substr(at + kProperty.size()));
    if(const size_t hash = head.find('#'); hash != std::string_view::npos) {
      target.modifier = decodeUri(head.substr(hash + 1));
      head            = head.substr(0, hash);
    }
    if(head.starts_with('/'))
      target.bone = decodeUri(head.substr(1));
  } else if(url.starts_with(kNamed))
    return std::nullopt;  // another node's: a worn item's dial, which isn't the figure's own
  else {
    // a hierarchical preset's "<node>:<file>#<bone>?<property>"
    const size_t hash  = url.find('#');
    const size_t query = hash == std::string_view::npos ? hash : url.find('?', hash);
    if(query == std::string_view::npos)
      return std::nullopt;
    target.bone     = decodeUri(url.substr(hash + 1, query - hash - 1));
    target.property = std::string(url.substr(query + 1));
  }
  if(target.property.ends_with(kValueSuffix))
    target.property.resize(target.property.size() - kValueSuffix.size());
  return target;
}
}  // namespace

std::expected<ShapePreset, std::string> readShapePreset(AssetStore& store, const std::string& file) {
  const auto duf = store.file(file);
  if(!duf)
    return std::unexpected(duf.error());
  const auto           scene = member((*duf)->root(), "scene");
  simdjson::dom::array animations;
  if(!scene || !member(*scene, "animations") || member(*scene, "animations")->get_array().get(animations) != simdjson::SUCCESS)
    return std::unexpected(std::format("{} sets nothing on a figure", file));
  ShapePreset out;
  for(const Element animation : animations) {
    // its last key's value: a number, or a yes or no
    simdjson::dom::array keys, last, first;
    const auto           held = member(animation, "keys");
    if(!held || held->get_array().get(keys) != simdjson::SUCCESS || keys.size() == 0
       || keys.at(keys.size() - 1).get_array().get(last) != simdjson::SUCCESS || last.size() <= kKeyValue)
      continue;
    // keys at more than one time: an animation, of which it is the last
    double from = 0.0, to = 0.0;
    if(keys.size() > 1 && keys.at(0).get_array().get(first) == simdjson::SUCCESS && first.size() > kKeyTime
       && first.at(kKeyTime).get_double().get(from) == simdjson::SUCCESS
       && last.at(kKeyTime).get_double().get(to) == simdjson::SUCCESS && from != to)
      out.animated = true;
    double number = 0.0;
    bool   on     = false;
    if(last.at(kKeyValue).get_double().get(number) != simdjson::SUCCESS) {
      if(last.at(kKeyValue).get_bool().get(on) != simdjson::SUCCESS)
        continue;
      number = on ? 1.0 : 0.0;
    }
    const auto target = targetOf(textOf(animation, "url"));
    if(!target) {
      ++out.unread;
      continue;
    }
    if(!target->modifier.empty()) {
      if(target->property == kDialValue && target->bone.empty())
        out.dials.emplace_back(target->modifier, float(number));
      else
        ++out.unread;
      continue;
    }
    // a bone's channel: its motion and axis
    const size_t slash  = target->property.find('/');
    const auto   motion = std::ranges::find(kMotions, std::string_view(target->property).substr(0, slash),
                                            &std::pair<std::string_view, Motion>::first);
    const auto   axis   = slash == std::string::npos ?
                              kAxes.end() :
                              std::ranges::find(kAxes, std::string_view(target->property).substr(slash + 1));
    if(motion == kMotions.end() || axis == kAxes.end() || (axis - kAxes.begin() == kGeneralAxis && motion->second != Motion::Scale)) {
      // a node's visibility, a light's or a material's channel: not the figure's shape
      continue;
    }
    out.pose.push_back({.bone = target->bone, .motion = motion->second, .axis = int(axis - kAxes.begin()), .value = float(number)});
  }
  return out;
}

}  // namespace fv::daz
