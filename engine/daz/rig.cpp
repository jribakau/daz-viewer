#include "engine/daz/rig.hpp"

#include "engine/daz/library.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <unordered_map>

namespace fv::daz {

namespace {
// what DSON calls the node types a skeleton is made of
constexpr std::string_view kBoneType   = "bone";
constexpr std::string_view kFigureType = "figure";
// the rotation orders DSON writes; any other reads as the first
constexpr std::string_view kRotationOrders[] = {"XYZ", "XZY", "YXZ", "YZX", "ZXY", "ZYX"};
// a skin's joint's weights as DSON keeps them: general (node) weights, else Genesis 2's TriAx ones
// per axis
constexpr std::string_view kTriAxAxes[] = {"x", "y", "z"};
// a skin modifier's settings block, and how it says a skin blends: dual quaternion, all of it or by a map
constexpr std::string_view kSkinSettings       = "skin_settings";
constexpr std::string_view kDualQuaternionMode = "DualQuat";
constexpr std::string_view kBlendedMode        = "BlendLinearDualQuat";
// a scale that is this close to nothing isn't divided out of a child: it would size it to infinity
constexpr float kLeastScale = 1e-6f;

int axisOf(std::string_view id) {
  return id == "x" ? 0 : id == "y" ? 1 : id == "z" ? 2 : -1;
}

// The x, y and z of a channel array ([{"id": "x", "value": 1}, ...]), each current_value over value,
// over `into`
void takeAxes(std::optional<Element> channels, glm::vec3& into) {
  simdjson::dom::array list;
  if(!channels || channels->get_array().get(list) != simdjson::SUCCESS)
    return;
  for(const Element channel : list)
    if(const int axis = axisOf(textOf(channel, "id")); axis >= 0) {
      double value = 0.0;
      for(const std::string_view field : {"value", "current_value"})
        if(const auto held = member(channel, field); held && held->get_double().get(value) == simdjson::SUCCESS)
          into[axis] = float(value);
    }
}

// A yes or no member (DSON writes true and false, an older tool 1 and 0), or `fallback`
bool flagOf(Element e, std::string_view key, bool fallback) {
  const auto held   = member(e, key);
  bool       flag   = fallback;
  double     number = 0.0;
  if(held && held->get_bool().get(flag) != simdjson::SUCCESS)
    flag = held->get_double().get(number) == simdjson::SUCCESS ? number != 0.0 : fallback;
  return flag;
}

// How `channel` (a DSON channel: its label, min, max, clamped, locked, visible) may be posed
ChannelControl controlOf(Element channel) {
  return {.label   = std::string(textOf(channel, "label", textOf(channel, "name"))),
          .min     = float(numberOf(channel, "min", -kUnlimited)),
          .max     = float(numberOf(channel, "max", kUnlimited)),
          .clamped = flagOf(channel, "clamped", false),
          .locked  = flagOf(channel, "locked", false),
          .visible = flagOf(channel, "visible", true)};
}

// The x, y and z of a channel array's controls, into `bone`'s of `motion`
void takeControls(std::optional<Element> channels, Motion motion, Bone& bone) {
  simdjson::dom::array list;
  if(!channels || channels->get_array().get(list) != simdjson::SUCCESS)
    return;
  for(const Element channel : list)
    if(const int axis = axisOf(textOf(channel, "id")); axis >= 0)
      bone.controls[channelSlot(motion, axis)] = controlOf(channel);
}

// what a formula's output names a joint's end point by, and the properties of each motion and of a
// joint's centre and axes
constexpr std::string_view kEndPoint      = "end_point";
constexpr std::string_view kMotionNames[] = {"rotation", "translation", "scale"};
constexpr std::string_view kAxisNames[]   = {"x", "y", "z", "general"};
constexpr std::string_view kCenterPoint   = "center_point";
constexpr std::string_view kOrientation   = "orientation";

glm::mat3 axisTurn(char axis, float degrees) {
  glm::vec3 about(0.0f);
  about[axis - 'X'] = 1.0f;
  return glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(degrees), about));
}
}  // namespace

float* BoneChannels::at(Motion motion, int axis) {
  if(motion == Motion::Scale && axis == kGeneralAxis)
    return &generalScale;
  if(axis < 0 || axis > 2)
    return nullptr;
  glm::vec3& of = motion == Motion::Rotation ? rotation : motion == Motion::Translation ? translation : scale;
  return &of[axis];
}

std::optional<uint32_t> Skeleton::find(std::string_view idOrName) const {
  for(const auto field : {&Bone::id, &Bone::name})
    for(size_t i = 0; i < bones.size(); ++i)
      if(bones[i].*field == idOrName)
        return uint32_t(i);
  return std::nullopt;
}

void takeChannels(Element node, BoneChannels& into) {
  takeAxes(member(node, "rotation"), into.rotation);
  takeAxes(member(node, "translation"), into.translation);
  takeAxes(member(node, "scale"), into.scale);
  if(const auto general = member(node, "general_scale"))
    for(const std::string_view field : {"value", "current_value"}) {
      double value = 0.0;
      if(const auto held = member(*general, field); held && held->get_double().get(value) == simdjson::SUCCESS)
        into.generalScale = float(value);
    }
}

Bone readBone(Element node) {
  const std::string id(textOf(node, "id"));
  Bone              bone{.id = id, .name = std::string(textOf(node, "name", id))};
  takeAxes(member(node, "center_point"), bone.center);
  takeAxes(member(node, "end_point"), bone.end);
  takeAxes(member(node, "orientation"), bone.orientation);
  const std::string_view order = textOf(node, "rotation_order");
  if(std::ranges::contains(kRotationOrders, order))
    bone.rotationOrder = std::string(order);
  bool inherits = true;
  if(const auto held = member(node, "inherits_scale"); held && held->get_bool().get(inherits) == simdjson::SUCCESS)
    bone.inheritsScale = inherits;
  takeChannels(node, bone.channels);
  bone.label = std::string(textOf(node, "label"));
  takeControls(member(node, "rotation"), Motion::Rotation, bone);
  takeControls(member(node, "translation"), Motion::Translation, bone);
  takeControls(member(node, "scale"), Motion::Scale, bone);
  if(const auto general = member(node, "general_scale"); general && general->is_object())
    bone.controls[channelSlot(Motion::Scale, kGeneralAxis)] = controlOf(*general);
  return bone;
}

std::optional<Skeleton> readSkeleton(const DsonFile& file) {
  simdjson::dom::array nodes;
  if(const auto held = member(file.root(), "node_library"); !held || held->get_array().get(nodes) != simdjson::SUCCESS)
    return std::nullopt;
  // each bone as the library has it, and the id of its parent
  std::vector<Bone>        read;
  std::vector<std::string> parentOf;
  std::vector<Element>     entries;
  for(const Element node : nodes) {
    const std::string_view type = textOf(node, "type");
    const std::string      id(textOf(node, "id"));
    if((type != kBoneType && type != kFigureType) || id.empty()
       || std::ranges::any_of(read, [&](const Bone& b) { return b.id == id; }))
      continue;  // the first of an id wins
    Bone                   bone   = readBone(node);
    const std::string_view parent = textOf(node, "parent");
    parentOf.push_back(decodeUri(parent.substr(parent.find('#') + 1)));
    read.push_back(std::move(bone));
    entries.push_back(node);
  }
  if(read.empty())
    return std::nullopt;

  // parents first: each bone once its parent is in, a bone whose parent isn't a bone at the root
  Skeleton                                out;
  std::unordered_map<std::string, size_t> readAt;
  for(size_t i = 0; i < read.size(); ++i)
    readAt.emplace(read[i].id, i);
  std::vector<std::optional<uint32_t>> placed(read.size());
  std::vector<size_t>                  order;
  for(bool progress = true; progress && order.size() < read.size();) {
    progress = false;
    for(size_t i = 0; i < read.size(); ++i) {
      if(placed[i])
        continue;
      const auto parent = readAt.find(parentOf[i]);
      if(parent != readAt.end() && parent->second != i && !placed[parent->second])
        continue;
      placed[i] = uint32_t(out.bones.size());
      out.bones.push_back(read[i]);
      out.bones.back().parent = parent != readAt.end() && parent->second != i ? placed[parent->second] : std::nullopt;
      order.push_back(i);
      progress = true;
    }
  }

  // the formulas each bone's entry holds, over the bones now numbered
  for(const size_t i : order) {
    simdjson::dom::array formulas;
    if(const auto held = member(entries[i], "formulas"); !held || held->get_array().get(formulas) != simdjson::SUCCESS)
      continue;
    for(const Element entry : formulas) {
      if(drivesEndPoint(outputProperty(entry)))
        continue;
      if(auto formula = readFormula(entry))
        out.formulas.push_back(std::move(*formula));
      else
        ++out.unread;
    }
  }
  return out;
}

bool drivesEndPoint(std::string_view property) {
  return property.starts_with(kEndPoint);
}

ChannelKey boneChannel(std::string_view bone, Motion motion, int axis) {
  return channelKey(bone, std::string(kMotionNames[size_t(motion)]) + "/" + std::string(kAxisNames[size_t(axis)]));
}

ChannelKey jointChannel(std::string_view bone, std::string_view property, int axis) {
  return channelKey(bone, std::string(property) + "/" + std::string(kAxisNames[size_t(axis)]));
}

void giveOwn(const Skeleton& skeleton, const std::vector<BoneChannels>& channels, ChannelValues& values) {
  for(size_t b = 0; b < skeleton.bones.size(); ++b) {
    BoneChannels own = channels[b];
    for(const Motion motion : {Motion::Rotation, Motion::Translation, Motion::Scale})
      for(int axis = 0; axis <= kGeneralAxis; ++axis)
        if(const float* value = own.at(motion, axis))
          values.setOwn(boneChannel(skeleton.bones[b].id, motion, axis), *value);
  }
}

std::vector<BoneChannels> drivenChannels(const Skeleton& skeleton, ChannelValues& values) {
  std::vector<BoneChannels> out(skeleton.bones.size());
  for(size_t b = 0; b < skeleton.bones.size(); ++b)
    for(const Motion motion : {Motion::Rotation, Motion::Translation, Motion::Scale})
      for(int axis = 0; axis <= kGeneralAxis; ++axis)
        if(float* to = out[b].at(motion, axis))
          *to = values.value(boneChannel(skeleton.bones[b].id, motion, axis));
  return out;
}

void moveJoints(Skeleton& skeleton, ChannelValues& values) {
  for(Bone& bone : skeleton.bones)
    for(int axis = 0; axis < 3; ++axis) {
      if(const ChannelKey center = jointChannel(bone.id, kCenterPoint, axis); values.driven(center))
        bone.center[axis] += values.value(center);
      if(const ChannelKey turn = jointChannel(bone.id, kOrientation, axis); values.driven(turn))
        bone.orientation[axis] += values.value(turn);
    }
}

glm::mat3 boneTurn(const Bone& bone, const glm::vec3& rotation) {
  const std::string_view order = bone.rotationOrder;
  const auto             at    = [&](char axis, const glm::vec3& of) { return of[axis - 'X']; };
  const glm::mat3 frame = axisTurn(order[0], at(order[0], bone.orientation)) * axisTurn(order[1], at(order[1], bone.orientation))
                          * axisTurn(order[2], at(order[2], bone.orientation));
  const glm::mat3 turn = axisTurn(order[2], at(order[2], rotation)) * axisTurn(order[1], at(order[1], rotation))
                         * axisTurn(order[0], at(order[0], rotation));
  return frame * turn * glm::transpose(frame);
}

std::vector<glm::mat4> boneLocals(const Skeleton& skeleton, const std::vector<BoneChannels>& channels, float metresPerUnit) {
  std::vector<glm::mat4> out;
  out.reserve(skeleton.bones.size());
  for(size_t i = 0; i < skeleton.bones.size(); ++i) {
    const Bone&         bone   = skeleton.bones[i];
    const BoneChannels& own    = channels[i];
    const glm::vec3     parent = bone.parent ? skeleton.bones[*bone.parent].center : glm::vec3(0.0f);
    glm::vec3           scale  = own.ownScale();
    if(!bone.inheritsScale && bone.parent) {
      const glm::vec3 theirs = channels[*bone.parent].ownScale();
      for(glm::length_t a = 0; a < 3; ++a)
        if(std::abs(theirs[a]) > kLeastScale)
          scale[a] /= theirs[a];
    }
    out.push_back(glm::translate(glm::mat4(1.0f), (bone.center - parent + own.translation) * metresPerUnit)
                  * glm::mat4(boneTurn(bone, own.rotation)) * glm::scale(glm::mat4(1.0f), scale));
  }
  return out;
}

std::optional<SkinWeights> readSkin(const DsonFile& file, std::string_view geometryId, size_t vertexCount) {
  simdjson::dom::array modifiers;
  if(const auto held = member(file.root(), "modifier_library"); !held || held->get_array().get(modifiers) != simdjson::SUCCESS)
    return std::nullopt;
  for(const Element modifier : modifiers) {
    const auto             skin     = member(modifier, "skin");
    const std::string_view geometry = skin ? textOf(*skin, "geometry") : std::string_view();
    if(!skin || decodeUri(geometry.substr(geometry.find('#') + 1)) != geometryId)
      continue;
    SkinWeights          out{.ofVertex = std::vector<std::vector<std::pair<uint32_t, float>>>(vertexCount)};
    simdjson::dom::array joints;
    if(const auto held = member(*skin, "joints"); !held || held->get_array().get(joints) != simdjson::SUCCESS)
      return std::nullopt;
    for(const Element joint : joints) {
      const std::string_view node  = textOf(joint, "node", textOf(joint, "id"));
      const auto             index = uint32_t(out.joints.size());
      out.joints.push_back(decodeUri(node.substr(node.find('#') + 1)));
      const auto add = [&](std::span<const double> row) {
        if(row.size() >= 2 && row[0] >= 0.0 && row[0] < double(vertexCount) && row[1] > 0.0)
          out.ofVertex[size_t(row[0])].emplace_back(index, float(row[1]));
      };
      if(const auto weights = member(joint, "node_weights"); weights && member(*weights, "values"))
        eachRow(*member(*weights, "values"), add);
      else if(const auto local = member(joint, "local_weights")) {
        // TriAx: each vertex by its strongest axis
        std::unordered_map<uint32_t, float> strongest;
        for(const std::string_view axis : kTriAxAxes)
          if(const auto held = member(*local, axis); held && member(*held, "values"))
            eachRow(*member(*held, "values"), [&](std::span<const double> row) {
              if(row.size() >= 2 && row[0] >= 0.0 && row[0] < double(vertexCount))
                strongest[uint32_t(row[0])] = std::max(strongest[uint32_t(row[0])], float(row[1]));
            });
        for(const auto& [vertex, weight] : strongest)
          if(weight > 0.0f)
            out.ofVertex[vertex].emplace_back(index, weight);
      }
    }
    // dual quaternion skinning, all of it or a map's share (a vertex the map leaves out has none)
    simdjson::dom::array extras;
    if(const auto held = member(modifier, "extra"); held && held->get_array().get(extras) == simdjson::SUCCESS)
      for(const Element block : extras) {
        if(textOf(block, "type") != kSkinSettings || textOf(block, "general_map_mode") != kDualQuaternionMode)
          continue;
        const auto map = member(block, "blend_weights");
        if(textOf(block, "blend_mode") != kBlendedMode || !map || !member(*map, "values")) {
          out.dualQuaternion.assign(vertexCount, 1.0f);
          continue;
        }
        out.dualQuaternion.assign(vertexCount, 0.0f);
        eachRow(*member(*map, "values"), [&](std::span<const double> row) {
          if(row.size() >= 2 && row[0] >= 0.0 && row[0] < double(vertexCount))
            out.dualQuaternion[size_t(row[0])] = float(std::clamp(row[1], 0.0, 1.0));
        });
      }
    // a vertex's weights add up to one (DAZ's auto_normalize_general)
    for(auto& weights : out.ofVertex) {
      float sum = 0.0f;
      for(const auto& [joint, weight] : weights)
        sum += weight;
      if(sum > 0.0f)
        for(auto& [joint, weight] : weights)
          weight /= sum;
    }
    return out;
  }
  return std::nullopt;
}

}  // namespace fv::daz
