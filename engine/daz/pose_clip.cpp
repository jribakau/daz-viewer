#include "engine/daz/pose_clip.hpp"

#include "engine/daz/retarget.hpp"
#include "engine/daz/shape_preset.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <set>

namespace fv::daz {

namespace {
// a key: its time, its value, then how it goes to the next
constexpr size_t kKeyTime  = 0;
constexpr size_t kKeyValue = 1;
constexpr size_t kKeyHow   = 2;
// what a preset's dial property is
constexpr std::string_view kDialValue = "value";
// how a key keeps its value up to the next, as DSON names it (in any case)
constexpr std::string_view kHeldWays[] = {"constant", "step"};

// Whether a key's interpolation (its third element: a name, or an array that starts with one) holds it
bool heldKey(simdjson::dom::array key) {
  Element how;
  if(key.size() <= kKeyHow || key.at(kKeyHow).get(how) != simdjson::SUCCESS)
    return false;
  if(simdjson::dom::array list; how.get_array().get(list) == simdjson::SUCCESS)
    if(list.size() == 0 || list.at(0).get(how) != simdjson::SUCCESS)
      return false;
  std::string_view name;
  if(how.get_string().get(name) != simdjson::SUCCESS)
    return false;
  std::string low(name);
  std::ranges::transform(low, low.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return std::ranges::contains(kHeldWays, std::string_view(low));
}

// What a channel's keys at rest are: a scale's 1, anything else's 0
float restOf(Motion motion) {
  return motion == Motion::Scale ? 1.0f : 0.0f;
}

// Whether a curve ever leaves `rest`
bool moves(const scene::Curve& curve, float rest) {
  return std::ranges::any_of(curve.keys, [rest](const scene::CurveKey& key) { return key.value != rest; });
}
}  // namespace

std::expected<PoseFile, std::string> readPoseFile(AssetStore& store, const std::string& file) {
  const auto duf = store.file(file);
  if(!duf)
    return std::unexpected(duf.error());
  const auto           scene = member((*duf)->root(), "scene");
  const auto           list  = scene ? member(*scene, "animations") : std::nullopt;
  simdjson::dom::array animations;
  if(!list || list->get_array().get(animations) != simdjson::SUCCESS)
    return std::unexpected(std::format("{} has no animation: it isn't a DAZ pose file", file));
  PoseFile out;
  for(const Element animation : animations) {
    simdjson::dom::array keys;
    const auto           held = member(animation, "keys");
    if(!held || held->get_array().get(keys) != simdjson::SUCCESS)
      continue;
    scene::Curve curve;
    for(const Element entry : keys) {
      simdjson::dom::array key;
      double               time = 0.0, value = 0.0;
      // a number's keys only: a node's shown or hidden isn't the figure's pose
      if(entry.get_array().get(key) != simdjson::SUCCESS || key.size() <= kKeyValue
         || key.at(kKeyTime).get_double().get(time) != simdjson::SUCCESS
         || key.at(kKeyValue).get_double().get(value) != simdjson::SUCCESS)
        continue;
      curve.keys.push_back({.time = float(time), .value = float(value), .held = heldKey(key)});
    }
    if(curve.keys.empty())
      continue;
    // in time order, as written they should be already
    std::ranges::stable_sort(curve.keys, {}, &scene::CurveKey::time);
    if(curve.keys.back().time != curve.keys.front().time)
      out.animated = true;
    // another node's: a worn item's dial (its visibility's keys aren't numbers), not its bones
    const auto target = presetTarget(textOf(animation, "url"));
    if(target && !target->node.empty() && !target->modifier.empty() && target->property == kDialValue && target->bone.empty()) {
      out.nodeDials.push_back({.node = target->node, .modifier = target->modifier, .curve = std::move(curve)});
      continue;
    }
    if(!target || !target->node.empty()) {
      ++out.unread;
      continue;
    }
    if(!target->modifier.empty()) {
      if(target->property == kDialValue && target->bone.empty())
        out.dials.emplace_back(target->modifier, std::move(curve));
      else
        ++out.unread;
      continue;
    }
    if(const auto channel = boneChannelOf(target->property))
      out.bones.push_back({.bone = target->bone, .motion = channel->first, .axis = channel->second, .curve = std::move(curve)});
  }
  return out;
}

std::vector<PoseValue> FigureClip::poseAt(float time) const {
  std::vector<PoseValue> out;
  out.reserve(bones.size());
  for(const BoneCurve& c : bones)
    out.push_back({.bone = c.bone, .motion = c.motion, .axis = c.axis, .value = c.curve.at(time)});
  return out;
}

std::vector<std::pair<std::string, float>> FigureClip::dialsAt(float time) const {
  std::vector<std::pair<std::string, float>> out;
  out.reserve(dials.size());
  for(const auto& [name, curve] : dials)
    out.emplace_back(name, curve.at(time));
  return out;
}

FigureClip clipOnFigure(AssetStore& store, const PoseFile& read, std::string_view file, const EditableFigure& figure) {
  FigureClip     out{.skipped = read.unread, .animated = read.animated};
  const PoseRig& rig = figure.poseRig();
  const auto     put = [&](const std::string& name, const scene::Curve& curve) {
    if(name.empty())
      out.skipped += moves(curve, 0.0f) ? 1 : 0;
    else
      out.dials.emplace_back(name, curve);
  };
  for(const auto& [modifier, curve] : read.dials) {
    std::string name = figure.nameOf(modifier);
    for(size_t i = 0; i < figure.items().size() && name.empty(); ++i)
      name = figure.nameOf(std::format("{}@{}", modifier, figure.items()[i].key));
    put(name, curve);
  }
  for(const PoseFile::NodeDial& dial : read.nodeDials) {
    const auto item = std::ranges::find_if(figure.items(), [&](const EditableFigure::Item& worn) {
      return worn.node == dial.node || worn.label == dial.node;
    });
    put(item == figure.items().end() ? std::string() : figure.nameOf(std::format("{}@{}", dial.modifier, item->key)), dial.curve);
  }
  // the bones it names, each once: most of them the figure's, it was made for this figure
  std::vector<std::string> named;
  {
    std::set<std::string> once;
    for(const BoneCurve& c : read.bones)
      if(!c.bone.empty() && c.motion != Motion::Scale && once.insert(c.bone).second)
        named.push_back(c.bone);
  }
  if(!namesRigBones(named, rig))
    if(const std::string source = sourceFigureFor(named, file); !source.empty())
      if(const auto made = store.file(source); made)
        if(const std::optional<Skeleton> from = readSkeleton(**made)) {
          std::vector<BoneCurve> curves = retargetCurves(read.bones, *from, figure.rig(), rig);
          if(!curves.empty()) {
            out.bones   = std::move(curves);
            out.madeFor = sourceFigureName(source);
            // skipped: what it names that is neither this figure's nor a bone of the skeleton it was made for
            const PoseRig fromRig = poseRigOf(*from, 0, {});
            for(const BoneCurve& c : read.bones)
              if(!c.bone.empty() && !rig.find(c.bone) && !fromRig.find(c.bone) && moves(c.curve, restOf(c.motion)))
                ++out.skipped;
          }
        }
  if(out.madeFor.empty())
    for(const BoneCurve& c : read.bones) {
      const PoseBone* bone = rig.find(c.bone.empty() ? figure.rootBone() : c.bone);
      if(!bone) {
        out.skipped += moves(c.curve, restOf(c.motion)) ? 1 : 0;
        continue;
      }
      if(bone->find(c.motion, c.axis))  // one it doesn't pose (locked) is left out, as a preset's
        out.bones.push_back({.bone = bone->id, .motion = c.motion, .axis = c.axis, .curve = c.curve});
    }
  for(const BoneCurve& c : out.bones)
    out.duration = std::max(out.duration, c.curve.end());
  for(const auto& [name, curve] : out.dials)
    out.duration = std::max(out.duration, curve.end());
  return out;
}

}  // namespace fv::daz
