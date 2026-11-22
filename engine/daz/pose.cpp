#include "engine/daz/pose.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <unordered_map>
#include <utility>

namespace fv::daz {

namespace {
// The groups' names as the Pose tab shows them, in PoseGroup's order
constexpr std::array<std::string_view, kPoseGroups> kGroupLabels = {
    "Figure", "Torso", "Head & neck", "Left arm", "Right arm", "Left leg", "Right leg", "Face", "Other"};

// What a bone's name (lower case, its side and separators off) says it is, as the old app's groupOf read
// it: words a face rig's bones start with, or have in them; a head's and a torso's start; a leg's and an
// arm's have in them (a toe's before a finger's: "indextoe")
constexpr std::string_view kFaceStarts[] = {"eye", "ear"};
constexpr std::string_view kFaceWords[] = {"brow",       "lid",          "lip",         "cheek",  "nose",     "nostril",
                                           "jaw",        "tongue",       "teeth",       "mouth",  "chin",     "squint",
                                           "nasolabial", "face",         "forehead",    "temple", "belowjaw", "center",
                                           "lash",       "upperfacerig", "lowerfacerig"};
constexpr std::string_view kHeadStarts[]  = {"head", "neck"};
constexpr std::string_view kTorsoStarts[] = {"hip", "pelvis", "abdomen", "chest", "spine", "pectoral"};
constexpr std::string_view kLegWords[]    = {"thigh", "shin", "foot", "toe", "metatarsal", "heel"};
constexpr std::string_view kArmWords[]    = {"collar", "shldr", "shoulder", "upperarm", "forearm", "hand",
                                             "carpal", "thumb", "index",    "mid",      "ring",    "pinky"};
// what a side is written as before a bone's name
constexpr std::string_view kLeftWord  = "left";
constexpr std::string_view kRightWord = "right";
// an eyeball's name after its side
constexpr std::string_view kEyeWord     = "eye";
constexpr std::string_view kEyeballWord = "eyeball";
// the bone the face rig hangs from, and what a twist bone's name has in it
constexpr std::string_view kHeadName  = "head";
constexpr std::string_view kTwistWord = "twist";
// what a vertex' weight must be over to count as its strongest joint's
constexpr float kLeastWeight = 0.0f;
// How near the sine of an Euler form's middle angle may come to 1 before the inner and outer axes are
// taken as one line (gimbal lock): nearer, the atan2s that part them read two terms of float noise
constexpr float kGimbalLock = 1e-6f;
// An aim's target nearer its eye than this, squared metres, gives it no way to look
constexpr float kLeastAimDistance2 = 1e-12f;
// A gaze this near straight behind the rest gaze (the cosine between them within this of -1) has no
// shortest turn to it: a half turn about the up axis is taken
constexpr float kStraightBehind = 1e-6f;

std::string lowered(std::string_view text) {
  std::string out(text);
  std::ranges::transform(out, out.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  return out;
}

bool startsWithAny(std::string_view text, std::span<const std::string_view> words) {
  return std::ranges::any_of(words, [&](std::string_view word) { return text.starts_with(word); });
}
bool containsAny(std::string_view text, std::span<const std::string_view> words) {
  return std::ranges::any_of(words, [&](std::string_view word) { return text.find(word) != std::string_view::npos; });
}

// A bone's name read: its side ('l', 'r' or 0) and the rest lower case without separators
// ("lBigToe_2": 'l', "bigtoe2"; "Left Eye": 'l', "eye"), as the old app's rig::parse read Genesis names
struct NameRead {
  char        side = 0;
  std::string token;
};
NameRead readName(std::string_view name) {
  NameRead         out;
  std::string_view rest              = name;
  const auto       upperOrUnderscore = [](char c) { return std::isupper(static_cast<unsigned char>(c)) || c == '_'; };
  // "left"/"right" in any case before a letter or an underscore
  const auto word = [&](std::string_view side) {
    return name.size() > side.size() && lowered(name.substr(0, side.size())) == side
           && (std::isalpha(static_cast<unsigned char>(name[side.size()])) || name[side.size()] == '_' || name[side.size()] == ' ');
  };
  if(name.size() > 1 && (name[0] == 'l' || name[0] == 'r') && upperOrUnderscore(name[1])) {
    out.side = name[0];
    rest     = name.substr(name.size() > 2 && name[1] == '_' ? 2 : 1);
  } else if(word(kLeftWord) || word(kRightWord)) {
    const size_t length = word(kLeftWord) ? kLeftWord.size() : kRightWord.size();
    out.side            = word(kLeftWord) ? 'l' : 'r';
    rest                = name.substr(length);
  }
  for(const char c : rest)
    if(c != '_' && c != '-' && !std::isspace(static_cast<unsigned char>(c)))
      out.token.push_back(char(std::tolower(static_cast<unsigned char>(c))));
  return out;
}

// A turn of `degrees` about axis `axis` ('X', 'Y' or 'Z')
glm::mat3 axisTurn(char axis, float degrees) {
  glm::vec3 about(0.0f);
  about[axis - 'X'] = 1.0f;
  return glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(degrees), about));
}

// `order` as DSON's rotation orders write it, else XYZ (what a bone of another reads as)
std::string_view orderOf(std::string_view order) {
  constexpr std::string_view kOrders[] = {"XYZ", "XZY", "YXZ", "YZX", "ZXY", "ZYX"};
  return std::ranges::contains(kOrders, order) ? order : kOrders[0];
}

// A bone's axes: its orientation's turn, its order's first axis outermost
glm::mat3 frameOf(const glm::vec3& orientation, std::string_view order) {
  const auto at = [&](char axis) { return orientation[axis - 'X']; };
  return axisTurn(order[0], at(order[0])) * axisTurn(order[1], at(order[1])) * axisTurn(order[2], at(order[2]));
}

// The value of `bone`'s channel in `values`' pose, the last of its id or name; none where they set none
const PoseValue* valueIn(const ShapeValues& values, const PoseBone& bone, const PoseAxis& axis) {
  const PoseValue* found = nullptr;
  for(const PoseValue& value : values.pose)
    if((value.bone == bone.id || value.bone == bone.name) && value.motion == axis.motion && value.axis == axis.axis)
      found = &value;
  return found;
}

// A change of `bone`'s `axis` to `value`, by the bone's id
PoseValue changeOf(const PoseBone& bone, const PoseAxis& axis, float value) {
  return {.bone = bone.id, .motion = axis.motion, .axis = axis.axis, .value = value};
}
}  // namespace

std::string_view poseGroupLabel(PoseGroup group) {
  return kGroupLabels[size_t(group)];
}

PoseGroup poseGroupOf(std::string_view name, bool root) {
  if(root)
    return PoseGroup::Figure;
  const NameRead read = readName(name);
  const auto     side = [&](PoseGroup left, PoseGroup right) {
    return read.side == 'l' ? left : read.side == 'r' ? right : PoseGroup::Other;
  };
  if(startsWithAny(read.token, kFaceStarts) || containsAny(read.token, kFaceWords))
    return PoseGroup::Face;
  if(startsWithAny(read.token, kHeadStarts))
    return PoseGroup::HeadNeck;
  if(startsWithAny(read.token, kTorsoStarts))
    return PoseGroup::Torso;
  if(read.side != 0 && containsAny(read.token, kLegWords))
    return side(PoseGroup::LeftLeg, PoseGroup::RightLeg);
  if(read.side != 0 && containsAny(read.token, kArmWords))
    return side(PoseGroup::LeftArm, PoseGroup::RightArm);
  return PoseGroup::Other;
}

bool isEyeBone(std::string_view name) {
  const std::string lower = lowered(name);
  for(const std::string_view side : {kLeftWord, kRightWord, std::string_view("l"), std::string_view("r")}) {
    if(!std::string_view(lower).starts_with(side))
      continue;
    std::string_view rest = std::string_view(lower).substr(side.size());
    if(!rest.empty() && (rest[0] == ' ' || rest[0] == '_' || rest[0] == '-'))
      rest.remove_prefix(1);
    if(rest == kEyeWord || rest == kEyeballWord)
      return true;
  }
  return false;
}

std::vector<int> poseCounterparts(std::span<const std::string> names) {
  std::vector<NameRead>                       read;
  std::map<std::pair<char, std::string>, int> at;
  for(size_t i = 0; i < names.size(); ++i) {
    read.push_back(readName(names[i]));
    if(read.back().side != 0)
      at.try_emplace({read.back().side, read.back().token}, int(i));  // of two that read the same, the first
  }
  std::vector<int> out(names.size(), -1);
  for(size_t i = 0; i < names.size(); ++i)
    if(read[i].side != 0)
      if(const auto other = at.find({read[i].side == 'l' ? 'r' : 'l', read[i].token}); other != at.end())
        out[i] = other->second;
  return out;
}

float PoseAxis::held(float value) const {
  return clamped ? std::clamp(value, min, max) : value;
}

float PoseAxis::straight() const {
  return std::clamp(motion == Motion::Scale ? 1.0f : 0.0f, min, max);
}

const PoseAxis* PoseBone::find(Motion motion, int axis) const {
  const auto found =
      std::ranges::find_if(axes, [&](const PoseAxis& each) { return each.motion == motion && each.axis == axis; });
  return found == axes.end() ? nullptr : &*found;
}

bool PoseBone::showsAny() const {
  return std::ranges::any_of(axes, [](const PoseAxis& axis) { return !axis.hidden; });
}

const PoseBone* PoseRig::find(std::string_view idOrName) const {
  for(const auto field : {&PoseBone::id, &PoseBone::name})
    for(const PoseBone& bone : bones)
      if(bone.*field == idOrName)
        return &bone;
  return nullptr;
}

PoseRig poseRigOf(const Skeleton& rig, uint32_t root, std::span<const uint32_t> itemBones) {
  PoseRig out;
  out.ofBone.assign(rig.bones.size(), -1);
  out.pickOf.assign(rig.bones.size(), -1);
  if(root >= rig.bones.size())
    return out;
  // the figure's own: its bone and every bone under it but its items' own; the face rig: under its head
  std::vector<uint8_t> own(rig.bones.size(), 0), face(rig.bones.size(), 0);
  own[root] = 1;
  for(size_t b = 0; b < rig.bones.size(); ++b) {
    const std::optional<uint32_t> parent = rig.bones[b].parent;
    if(b != root && parent && *parent < b && own[*parent] && !std::ranges::contains(itemBones, uint32_t(b)))
      own[b] = 1;
    if(parent && *parent < b && (face[*parent] || lowered(rig.bones[*parent].name) == kHeadName))
      face[b] = 1;
  }
  std::vector<std::string> names;
  for(uint32_t b = 0; b < rig.bones.size(); ++b) {
    if(!own[b])
      continue;
    const Bone& bone = rig.bones[b];
    PoseBone    listed{.bone  = b,
                       .id    = bone.id,
                       .name  = bone.name,
                       .label = bone.label.empty() ? bone.name : bone.label,
                       .group = poseGroupOf(bone.name, b == root)};
    listed.face        = face[b] || listed.group == PoseGroup::Face;
    BoneChannels files = bone.channels;
    for(const Motion motion : {Motion::Rotation, Motion::Translation, Motion::Scale})
      for(int axis = 0; axis <= kGeneralAxis; ++axis) {
        const float* initial = files.at(motion, axis);
        if(!initial)
          continue;
        // what isn't locked and has room to move, hidden by DAZ Studio or not (the old app's PoseRig:
        // Genesis' Scale X, Y and Z, a figure's teeth)
        const ChannelControl& control = bone.controls[channelSlot(motion, axis)];
        if(control.locked || !(control.max > control.min))
          continue;
        listed.axes.push_back({.motion  = motion,
                               .axis    = axis,
                               .label   = control.label,
                               .min     = control.min,
                               .max     = control.max,
                               .clamped = control.clamped,
                               .hidden  = !control.visible,
                               .initial = *initial});
      }
    out.ofBone[b] = int32_t(out.bones.size());
    names.push_back(bone.name);
    out.bones.push_back(std::move(listed));
  }
  const std::vector<int> mirror = poseCounterparts(names);
  for(size_t i = 0; i < out.bones.size(); ++i)
    if(mirror[i] >= 0)
      out.bones[i].mirror = uint32_t(mirror[i]);

  // what a click picks: a bone that poses something DAZ Studio shows, the face rig's head, else the
  // nearest above; a twist beside the chain (Genesis 9's l_forearmtwist1: a bone with none under it,
  // which formulas turn as its limb turns) its limb, as DAZ Studio picks the limb there
  int32_t head = -1;
  for(size_t i = 0; i < out.bones.size(); ++i)
    if(lowered(out.bones[i].name) == kHeadName && out.bones[i].showsAny())
      head = int32_t(i);
  std::vector<uint8_t> hasChild(rig.bones.size(), 0);
  for(const Bone& bone : rig.bones)
    if(bone.parent && *bone.parent < rig.bones.size())
      hasChild[*bone.parent] = 1;
  const auto twistHelper = [&](uint32_t b) {
    return !hasChild[b] && lowered(rig.bones[b].name).find(kTwistWord) != std::string::npos;
  };
  for(uint32_t b = 0; b < rig.bones.size(); ++b) {
    const int32_t listed = out.ofBone[b];
    if(listed >= 0 && out.bones[size_t(listed)].face && head >= 0)
      out.pickOf[b] = head;
    else if(listed >= 0 && b != root && out.bones[size_t(listed)].showsAny() && !twistHelper(b))
      out.pickOf[b] = listed;
    else if(b != root && rig.bones[b].parent && *rig.bones[b].parent < b)
      out.pickOf[b] = out.pickOf[*rig.bones[b].parent];
  }
  return out;
}

float poseValueOf(const ShapeValues& values, const PoseBone& bone, const PoseAxis& axis) {
  const PoseValue* value = valueIn(values, bone, axis);
  return value ? value->value : axis.initial;
}

bool posed(const ShapeValues& values, const PoseBone& bone) {
  return std::ranges::any_of(bone.axes,
                             [&](const PoseAxis& axis) { return poseValueOf(values, bone, axis) != axis.initial; });
}

size_t posedCount(const ShapeValues& values, const PoseRig& rig) {
  return PoseReading(values, rig).posedCount();
}

PoseReading::PoseReading(const ShapeValues& values, const PoseRig& rig) {
  // each channel at its files' value, and the bones each id and name names, in their order
  std::unordered_map<std::string_view, std::vector<uint32_t>> named;
  m_first.reserve(rig.bones.size());
  for(uint32_t b = 0; b < rig.bones.size(); ++b) {
    const PoseBone& bone = rig.bones[b];
    m_first.push_back(m_values.size());
    for(const PoseAxis& axis : bone.axes)
      m_values.push_back(axis.initial);
    named[bone.id].push_back(b);
    if(bone.name != bone.id)
      named[bone.name].push_back(b);
  }
  // then each value of the pose on the channel of every bone of its id or name, the last of them kept
  // (poseValueOf's)
  for(const PoseValue& value : values.pose) {
    const auto bones = named.find(value.bone);
    if(bones == named.end())
      continue;
    for(const uint32_t b : bones->second) {
      const std::vector<PoseAxis>& axes = rig.bones[b].axes;
      for(size_t a = 0; a < axes.size(); ++a)
        if(axes[a].motion == value.motion && axes[a].axis == value.axis)
          m_values[m_first[b] + a] = value.value;
    }
  }
  m_posed.assign(rig.bones.size(), 0);
  for(uint32_t b = 0; b < rig.bones.size(); ++b) {
    const std::vector<PoseAxis>& axes = rig.bones[b].axes;
    for(size_t a = 0; a < axes.size() && !m_posed[b]; ++a)
      m_posed[b] = m_values[m_first[b] + a] != axes[a].initial;
    m_posedCount += m_posed[b];
  }
}

PoseApplied applyPose(ShapeValues& values, const PoseRig& rig, std::span<const PoseValue> changes) {
  PoseApplied out;
  for(const PoseValue& change : changes) {
    const PoseBone* bone = rig.find(change.bone);
    const PoseAxis* axis = bone ? bone->find(change.motion, change.axis) : nullptr;
    if(!axis) {
      const float rest = change.motion == Motion::Scale ? 1.0f : 0.0f;
      ++(bone || change.value == rest ? out.ignored : out.skipped);
      continue;
    }
    ++out.applied;
    const float value = axis->held(change.value);
    const auto  same  = [&](const PoseValue& set) {
      return (set.bone == bone->id || set.bone == bone->name) && set.motion == axis->motion && set.axis == axis->axis;
    };
    const float before = poseValueOf(values, *bone, *axis);
    std::erase_if(values.pose, same);
    // back where its files stand it: no longer the user's
    if(value != axis->initial)
      values.pose.push_back(changeOf(*bone, *axis, value));
    out.changed = out.changed || value != before;
  }
  return out;
}

std::vector<PoseValue> resetChanges(const ShapeValues& values, const PoseRig& rig) {
  const PoseReading      now(values, rig);
  std::vector<PoseValue> out;
  for(uint32_t b = 0; b < rig.bones.size(); ++b) {
    const PoseBone& bone = rig.bones[b];
    for(size_t a = 0; a < bone.axes.size(); ++a)
      if(now.value(b, a) != bone.axes[a].initial)
        out.push_back(changeOf(bone, bone.axes[a], bone.axes[a].initial));
  }
  return out;
}

std::vector<PoseValue> boneResetChanges(const ShapeValues& values, const PoseBone& bone) {
  std::vector<PoseValue> out;
  for(const PoseAxis& axis : bone.axes)
    if(poseValueOf(values, bone, axis) != axis.initial)
      out.push_back(changeOf(bone, axis, axis.initial));
  return out;
}

std::vector<PoseValue> defaultPoseChanges(const ShapeValues& values, const PoseRig& rig) {
  const PoseReading      now(values, rig);
  std::vector<PoseValue> out;
  for(uint32_t b = 0; b < rig.bones.size(); ++b) {
    const PoseBone& bone = rig.bones[b];
    if(bone.group == PoseGroup::Figure)
      continue;  // the figure stays where it stands
    for(size_t a = 0; a < bone.axes.size(); ++a)
      if(now.value(b, a) != bone.axes[a].straight())
        out.push_back(changeOf(bone, bone.axes[a], bone.axes[a].straight()));
  }
  return out;
}

float mirroredValue(Motion motion, int axis, float value) {
  const bool flips = (motion == Motion::Rotation && (axis == 1 || axis == 2)) || (motion == Motion::Translation && axis == 0);
  return flips && value != 0.0f ? -value : value;
}

std::vector<PoseValue> mirrorChanges(const ShapeValues& values, const PoseRig& rig) {
  const PoseReading      now(values, rig);
  std::vector<PoseValue> out;
  for(uint32_t b = 0; b < rig.bones.size(); ++b) {
    // what it takes: its counterpart's channel where it has one of this axis, else its own
    const PoseBone& bone = rig.bones[b];
    const uint32_t  f    = bone.mirror.value_or(b);
    const PoseBone& from = rig.bones[f];
    for(size_t a = 0; a < bone.axes.size(); ++a) {
      const PoseAxis& axis   = bone.axes[a];
      const PoseAxis* source = from.find(axis.motion, axis.axis);
      const float     value  = source ? now.value(f, size_t(source - from.axes.data())) : now.value(b, a);
      const float     taken  = axis.held(mirroredValue(axis.motion, axis.axis, value));
      if(taken != now.value(b, a))
        out.push_back(changeOf(bone, axis, taken));
    }
  }
  return out;
}

std::vector<PoseValue> symmetryChanges(const ShapeValues& values, const PoseRig& rig, bool leftToRight) {
  const PoseReading      now(values, rig);
  std::vector<PoseValue> out;
  const char             taking = leftToRight ? 'r' : 'l';
  for(uint32_t b = 0; b < rig.bones.size(); ++b) {
    const PoseBone& bone = rig.bones[b];
    if(!bone.mirror || readName(bone.name).side != taking)
      continue;
    const PoseBone& from = rig.bones[*bone.mirror];
    for(size_t a = 0; a < bone.axes.size(); ++a) {
      const PoseAxis& axis = bone.axes[a];
      if(const PoseAxis* source = from.find(axis.motion, axis.axis)) {
        const float taken =
            axis.held(mirroredValue(axis.motion, axis.axis, now.value(*bone.mirror, size_t(source - from.axes.data()))));
        if(taken != now.value(b, a))
          out.push_back(changeOf(bone, axis, taken));
      }
    }
  }
  return out;
}

std::vector<PoseValue> copiedPose(const ShapeValues& values, const PoseRig& rig) {
  const PoseReading      now(values, rig);
  std::vector<PoseValue> out;
  for(uint32_t b = 0; b < rig.bones.size(); ++b) {
    const PoseBone& bone = rig.bones[b];
    for(size_t a = 0; a < bone.axes.size(); ++a)
      out.push_back({.bone = bone.name, .motion = bone.axes[a].motion, .axis = bone.axes[a].axis, .value = now.value(b, a)});
  }
  return out;
}

glm::mat3 poseTurn(const glm::vec3& orientation, std::string_view order, const glm::vec3& rotation) {
  const std::string_view known = orderOf(order);
  const glm::mat3        frame = frameOf(orientation, known);
  const auto             at    = [&](char axis) { return rotation[axis - 'X']; };
  const glm::mat3 turn = axisTurn(known[2], at(known[2])) * axisTurn(known[1], at(known[1])) * axisTurn(known[0], at(known[0]));
  return frame * turn * glm::transpose(frame);
}

glm::vec3 poseChannelAxis(const glm::vec3& orientation, std::string_view order, const glm::vec3& rotation, int axis) {
  const std::string_view known = orderOf(order);
  // turn = O R_C(c) R_B(b) R_A(a) O^-1: a change of C turns about O e_C, of B about O R_C(c) e_B, of
  // A about O R_C(c) R_B(b) e_A
  glm::mat3 outside = frameOf(orientation, known);
  for(int k = 2; k >= 0; --k) {
    const char letter = known[size_t(k)];
    if(letter - 'X' == axis) {
      glm::vec3 unit(0.0f);
      unit[axis] = 1.0f;
      return glm::normalize(outside * unit);
    }
    outside = outside * axisTurn(letter, rotation[letter - 'X']);
  }
  return glm::vec3(0.0f);
}

glm::vec3 poseRotationOf(const glm::mat3& turn, const glm::vec3& orientation, std::string_view order, const glm::vec3& near) {
  const std::string_view known = orderOf(order);
  const glm::mat3        frame = frameOf(orientation, known);
  // M = R_C(c) R_B(b) R_A(a) for an order "ABC": its first axis innermost
  const glm::mat3 m = glm::transpose(frame) * turn * frame;
  const int       i = known[0] - 'X', j = known[1] - 'X', k = known[2] - 'X';
  // the order's handedness: +1 for XYZ, YZX and ZXY, -1 for the others
  const float e = (j - i + 3) % 3 == 1 ? 1.0f : -1.0f;
  // glm's m[column][row]: the element of row r and column c is m[c][r]
  const auto  at   = [&](int row, int column) { return m[column][row]; };
  const float sinB = std::clamp(-e * at(k, i), -1.0f, 1.0f);
  const float b    = std::asin(sinB);
  float       a = 0.0f, c = 0.0f;
  if(std::abs(sinB) < 1.0f - kGimbalLock) {
    a = std::atan2(e * at(k, j), at(k, k));
    c = std::atan2(e * at(j, i), at(i, i));
  } else {
    // locked: the inner and outer axes turn about one line; the inner keeps what it had, and
    // R_C(c) R_B(b) e_B = R_C(c) e_B gives the outer from its B and A parts
    a                    = glm::radians(near[i]);
    const glm::mat3 rest = m * glm::transpose(axisTurn(char('X' + i), near[i]));
    c                    = std::atan2(-e * rest[j][i], rest[j][j]);
  }
  const float degrees = 180.0f / std::numbers::pi_v<float>;
  // its two forms: (a, b, c) and (a + 180, 180 - b, c + 180), each any number of turns round
  const auto nearest = [&](bool other, float& cost) {
    glm::vec3 out(0.0f);
    out[i] = a * degrees + (other ? 180.0f : 0.0f);
    out[j] = other ? 180.0f - b * degrees : b * degrees;
    out[k] = c * degrees + (other ? 180.0f : 0.0f);
    cost   = 0.0f;
    for(int x = 0; x < 3; ++x) {
      out[x] += 360.0f * std::round((near[x] - out[x]) / 360.0f);
      cost += (out[x] - near[x]) * (out[x] - near[x]);
    }
    return out;
  };
  float           costA = 0.0f, costB = 0.0f;
  const glm::vec3 first  = nearest(false, costA);
  const glm::vec3 second = nearest(true, costB);
  return costB < costA ? second : first;
}

std::optional<glm::vec3> aimRotation(const glm::vec3& orientation,
                                     std::string_view order,
                                     const glm::mat3& parent,
                                     const glm::vec3& from,
                                     const glm::vec3& target,
                                     const glm::vec3& near) {
  const glm::vec3 toward = target - from;
  if(glm::dot(toward, toward) < kLeastAimDistance2)
    return std::nullopt;
  // the way to it in the parent's frame, and the shortest turn from the rest gaze to it (straight
  // behind: a half turn about the up axis)
  const glm::vec3 local = glm::normalize(glm::transpose(parent) * glm::normalize(toward));
  const glm::vec3 gaze(0.0f, 0.0f, 1.0f);
  const float     along = glm::dot(gaze, local);
  const glm::quat aim   = along < -1.0f + kStraightBehind ?
                              glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0.0f, 1.0f, 0.0f)) :
                              glm::normalize(glm::quat(1.0f + along, glm::cross(gaze, local)));
  return poseRotationOf(glm::mat3_cast(aim), orientation, order, near);
}

std::vector<glm::mat4> nodeWorlds(const scene::Model& model, const scene::NodePose& pose, const glm::mat4& toWorld) {
  const bool             posed = pose.size() == model.nodes.size();
  std::vector<glm::mat4> world(model.nodes.size());
  for(size_t i = 0; i < model.nodes.size(); ++i) {
    const glm::mat4&              local  = posed ? pose[i] : model.nodes[i].local;
    const std::optional<uint32_t> parent = model.nodes[i].parent;
    world[i]                             = (parent && *parent < i ? world[*parent] : toWorld) * local;
  }
  return world;
}

std::optional<uint32_t> pickBone(const PoseRig& rig, const scene::Model& model, const scene::NodePose& pose, const glm::vec3& hit) {
  const std::vector<glm::mat4> world = nodeWorlds(model, pose, glm::mat4(1.0f));
  // the hit as each joint of each skin carries it back to where its vertices are bound; and what a
  // vertex of the joint's picks (none: nothing)
  std::vector<std::vector<glm::vec3>> back(model.skins.size());
  std::vector<std::vector<int32_t>>   picks(model.skins.size());
  for(size_t s = 0; s < model.skins.size(); ++s) {
    const scene::Skin& skin = model.skins[s];
    for(size_t j = 0; j < skin.joints.size(); ++j) {
      const uint32_t  node  = skin.joints[j];
      const glm::mat4 joint = world[node] * skin.inverseBinds[j];
      back[s].push_back(glm::vec3(glm::inverse(joint) * glm::vec4(hit, 1.0f)));
      // the model's node n is the rig's bone n - 1
      picks[s].push_back(node >= 1 && node - 1 < rig.pickOf.size() ? rig.pickOf[node - 1] : -1);
    }
  }
  float   nearest = std::numeric_limits<float>::infinity();
  int32_t picked  = -1;
  for(const scene::ModelVertices& set : model.vertices) {
    if(!set.skin || *set.skin >= model.skins.size() || set.strands || set.influences.empty())
      continue;  // a strand hair's points lie off its surface: the scalp under it says
    const std::vector<glm::vec3>& to   = back[*set.skin];
    const std::vector<int32_t>&   pick = picks[*set.skin];
    const std::vector<glm::vec3>& at   = set.vertices.positions;
    for(size_t v = 0; v < at.size(); ++v) {
      // its strongest joint, of every set of its influences
      float    strongest = kLeastWeight;
      uint32_t joint     = std::numeric_limits<uint32_t>::max();
      for(const scene::Influences& influences : set.influences) {
        if(v >= influences.weights.size())
          continue;
        for(glm::length_t k = 0; k < glm::vec4::length(); ++k)
          if(influences.weights[v][k] > strongest) {
            strongest = influences.weights[v][k];
            joint     = influences.joints[v][k];
          }
      }
      if(joint >= to.size() || pick[joint] < 0)
        continue;
      const glm::vec3 d        = at[v] - to[joint];
      const float     distance = glm::dot(d, d);
      if(distance < nearest) {
        nearest = distance;
        picked  = pick[joint];
      }
    }
  }
  return picked >= 0 ? std::optional(uint32_t(picked)) : std::nullopt;
}

}  // namespace fv::daz
