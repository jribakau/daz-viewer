#include "engine/daz/retarget.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <unordered_map>

namespace fv::daz {

namespace {
// How far apart two figures' upper arms rest, degrees, past which one stands in a T and the other in an
// A: the arm is re-aimed onto the source's. Genesis 8's and 9's rest 2 degrees apart, Genesis 2's some 45
// from them.
constexpr float kDefaultPoseApart = 15.0f;
// The longest gap between two of a file's keys left without keys of the figure's own, seconds: a mocap
// file's frame. Over a longer one the figure's channels, easing on its own axes, would part from the source's.
constexpr float kKeyStep = 1.0f / 30.0f;
// The most such keys a file gets in all (each a step counted, kept or not): ten minutes of them. Past it
// the file's own keys alone are retargeted, so a file of a key far off (a malformed time) costs no more
// than a long take
constexpr size_t kMostFillerKeys = 18000;
// A bone fitted to a turn it lacks axes for (fitAxes): its Gauss-Newton steps at most, the nudge its
// slopes are measured over (degrees), the damping that keeps a step finite, its largest step (degrees),
// the step it stops below, and how much of the bone's roll weighs beside where it points
constexpr int    kFitSteps       = 12;
constexpr float  kFitNudge       = 0.05f;
constexpr double kFitDamping     = 1e-6;
constexpr double kFitLargestStep = 30.0;
constexpr double kFitDone        = 1e-4;
constexpr float  kRollWeight     = 0.2f;
constexpr double kSingular       = 1e-12;
// A turn about an axis the bone hasn't, degrees, smaller than this is nothing it lacks
constexpr float kLacking = 0.01f;
// A direction this close to straight up (its y) is crossed with x, not with up, for a side of it
constexpr float kNearlyUp = 0.9f;
// What is left of a hinge's axis across its limb, squared, below which it lies too near the limb to say
// how it turns about it
constexpr float kAcross = 0.5f;
// A hip lower than this, centimetres, has no height to scale its move by
constexpr float kLeastHipHeight = 1.0f;
// The shortest a vector may be and still have a direction
constexpr float kShortest = 1e-6f;
// A rotation order's letters, DSON's, and the one a bone of another reads as
constexpr std::string_view kOrders[] = {"XYZ", "XZY", "YXZ", "YZX", "ZXY", "ZYX"};
// The axes' names, as a channel is keyed
constexpr int kAxes = 3;

// Genesis 2, 3, 8, 8.1 and 9's names for a part as one (the old skeleton spec's alias table): Genesis 8's
// Bend and Twist limbs, its lower and upper abdomen, chest and neck, numbered toes; Genesis 9's collar called
// a shoulder, its numbered twist helpers and metacarpals
const std::unordered_map<std::string_view, std::string_view>& aliases() {
  static const std::unordered_map<std::string_view, std::string_view> table{
      {"thighbend", "thigh"},
      {"thightwist", "thigh"},
      {"thightwist1", "thigh"},
      {"thightwist2", "thigh"},
      {"metatarsals", "metatarsal"},
      {"toe", "toes"},
      {"heel", "foot"},
      {"bigtoe", "bigtoe1"},
      {"smalltoe1", "indextoe1"},
      {"smalltoe12", "indextoe2"},
      {"smalltoe2", "midtoe1"},
      {"smalltoe22", "midtoe2"},
      {"smalltoe3", "ringtoe1"},
      {"smalltoe32", "ringtoe2"},
      {"smalltoe4", "pinkytoe1"},
      {"smalltoe42", "pinkytoe2"},
      {"abdomen", "spine1"},
      {"abdomenlower", "spine1"},
      {"abdomen2", "spine2"},
      {"abdomenupper", "spine2"},
      {"chest", "spine3"},
      {"chestlower", "spine3"},
      {"chestupper", "spine4"},
      {"neck", "neck1"},
      {"necklower", "neck1"},
      {"neckupper", "neck2"},
      {"shoulder", "collar"},
      {"shldr", "upperarm"},
      {"shldrbend", "upperarm"},
      {"shldrtwist", "upperarm"},
      {"upperarmtwist1", "upperarm"},
      {"upperarmtwist2", "upperarm"},
      {"forearmbend", "forearm"},
      {"forearmtwist", "forearm"},
      {"forearmtwist1", "forearm"},
      {"forearmtwist2", "forearm"},
      {"handanchor", "hand"},
      {"carpal1", "indexmc"},
      {"carpal2", "midmc"},
      {"carpal3", "ringmc"},
      {"carpal4", "pinkymc"},
      {"indexmetacarpal", "indexmc"},
      {"midmetacarpal", "midmc"},
      {"ringmetacarpal", "ringmc"},
      {"pinkymetacarpal", "pinkymc"},
  };
  return table;
}

std::string lower(std::string_view text) {
  std::string out(text);
  std::ranges::transform(out, out.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return out;
}

bool contains(std::string_view text, std::string_view word) {
  return text.find(word) != std::string_view::npos;
}

// A vector's direction; none (zero) for one too short to have one
glm::vec3 directionOf(const glm::vec3& v) {
  const float length = glm::length(v);
  return length > kShortest ? v / length : glm::vec3(0.0f);
}

// `v` without what lies along `about` (a unit vector), as a unit vector; zero when nothing is left
glm::vec3 across(const glm::vec3& v, const glm::vec3& about) {
  return directionOf(v - about * glm::dot(v, about));
}

// The shortest turn from unit vector `a` to unit vector `b`; straight back, a half turn about one across
glm::quat turnFromTo(const glm::vec3& a, const glm::vec3& b) {
  const float along = glm::dot(a, b);
  if(along < -1.0f + kShortest) {
    const glm::vec3 side = directionOf(glm::cross(a, std::abs(a.x) < kNearlyUp ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0)));
    return glm::angleAxis(std::numbers::pi_v<float>, side);
  }
  return glm::normalize(glm::quat(1.0f + along, glm::cross(a, b)));
}

std::string_view orderOf(std::string_view order) {
  return std::ranges::contains(kOrders, order) ? order : kOrders[0];
}

glm::mat3 axisTurn(char axis, float degrees) {
  glm::vec3 about(0.0f);
  about[axis - 'X'] = 1.0f;
  return glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(degrees), about));
}

// A bone's axes: its orientation's turn, its order's first axis outermost
glm::quat frameOf(const Bone& bone) {
  const std::string_view order = orderOf(bone.rotationOrder);
  const auto             at    = [&](char axis) { return bone.orientation[axis - 'X']; };
  return glm::quat_cast(axisTurn(order[0], at(order[0])) * axisTurn(order[1], at(order[1])) * axisTurn(order[2], at(order[2])));
}

// A bone's turn as its rotation channels give it (degrees about x, y and z)
glm::quat localTurn(const Bone& bone, const glm::vec3& degrees) {
  return glm::normalize(glm::quat_cast(poseTurn(bone.orientation, bone.rotationOrder, degrees)));
}

// The rotation channels that turn `bone` as `turn` does, of their forms the one nearest `near`
glm::vec3 channelsOf(const Bone& bone, const glm::quat& turn, const glm::vec3& near) {
  return poseRotationOf(glm::mat3_cast(turn), bone.orientation, bone.rotationOrder, near);
}

// A rig's own bones (PoseRig's) as limbs: each one's parent among them, its part and side, and per part
// and side the limb's bones from its top down its own chain
struct Limbs {
  using Key = std::pair<std::string, char>;

  const Skeleton&                 skeleton;
  const PoseRig&                  rig;
  std::vector<int>                parent;  // per rig bone, -1 for the root
  std::vector<Key>                slotOf;  // per rig bone
  std::map<Key, std::vector<int>> limb;
  int                             root = -1;

  Limbs(const Skeleton& s, const PoseRig& r)
      : skeleton(s)
      , rig(r) {
    const size_t count = rig.bones.size();
    parent.assign(count, -1);
    for(size_t i = 0; i < count; ++i) {
      for(std::optional<uint32_t> n = skeleton.bones[rig.bones[i].bone].parent; n; n = skeleton.bones[*n].parent)
        if(*n < rig.ofBone.size() && rig.ofBone[*n] >= 0) {
          parent[i] = rig.ofBone[*n];
          break;
        }
      const BoneName name = readBoneName(rig.bones[i].name.empty() ? rig.bones[i].id : rig.bones[i].name);
      slotOf.emplace_back(name.slot, name.side);
      if(parent[i] < 0 && root < 0)
        root = int(i);
    }
    // a limb's bones in order from the top, down its own chain: a twist bone the next limb hangs from
    // (Genesis 8's), not one at its side that formulas turn (Genesis 9's), which is left to them
    std::vector<uint8_t> onChain(count, 0);
    for(size_t c = 0; c < count; ++c)
      if(const int a = parent[c]; a >= 0 && slotOf[size_t(a)] != slotOf[c])
        for(int x = a; x >= 0 && slotOf[size_t(x)] == slotOf[size_t(a)]; x = parent[size_t(x)])
          onChain[size_t(x)] = 1;
    std::map<Key, std::vector<int>> all;
    for(size_t i = 0; i < count; ++i)
      all[slotOf[i]].push_back(int(i));
    for(auto& [key, list] : all) {
      std::ranges::stable_sort(list, {}, [&](int b) { return depth(b); });
      std::vector<int>& kept = limb[key];
      for(size_t k = 0; k < list.size(); ++k)
        if(k == 0 || onChain[size_t(list[k])])
          kept.push_back(list[k]);
    }
  }
  const Bone& bone(int b) const { return skeleton.bones[rig.bones[size_t(b)].bone]; }
  int         depth(int b) const {
    int d = 0;
    for(int p = parent[size_t(b)]; p >= 0; p = parent[size_t(p)])
      ++d;
    return d;
  }
  // which way a limb points at rest: from its top bone's joint to its last bone's end
  glm::vec3 direction(const std::vector<int>& bones) const {
    return directionOf(bone(bones.back()).end - bone(bones.front()).center);
  }
  // a bone's own direction at rest, from its joint to its end
  glm::vec3 own(int b) const { return directionOf(bone(b).end - bone(b).center); }
  // the top bone's twist axis (0 x, 1 y, 2 z): its rotation order's first, whose turn its Euler makes first
  int twistAxis(const std::vector<int>& bones) const { return orderOf(bone(bones.front()).rotationOrder)[0] - 'X'; }
  // a hinge's axis at rest, in the body's space: the one axis but its twist its top bone bends on (an
  // elbow); none for a limb that bends more ways
  std::optional<glm::vec3> hinge(const std::vector<int>& bones) const {
    const PoseBone& top   = rig.bones[size_t(bones.front())];
    const int       twist = twistAxis(bones);
    int             axis  = -1;
    for(int a = 0; a < kAxes; ++a)
      if(a != twist && top.find(Motion::Rotation, a)) {
        if(axis >= 0)
          return std::nullopt;
        axis = a;
      }
    if(axis < 0)
      return std::nullopt;
    glm::vec3 unit(0.0f);
    unit[axis] = 1.0f;
    return frameOf(bone(bones.front())) * unit;
  }
  // the limbs whose top bone hangs from one of `bones`
  std::vector<const std::vector<int>*> below(const std::vector<int>& bones) const {
    std::vector<const std::vector<int>*> out;
    for(const auto& [key, list] : limb)
      if(const int p = parent[size_t(list.front())]; p >= 0 && std::ranges::contains(bones, p))
        out.push_back(&list);
    return out;
  }
};

// The channels for local turn `goal` (`want`: its Euler, degrees) on a bone that lacks some of its axes:
// those 0, and the ones it has fitted so it points where `goal` would point it (`dir`, its own direction at
// rest), with a little of its roll: a few damped Gauss-Newton steps
glm::vec3 fitAxes(const Bone& bone, const PoseBone& pose, const glm::quat& goal, const glm::vec3& dir, glm::vec3 want) {
  std::vector<int> free;
  bool             lacks = false;
  for(int a = 0; a < kAxes; ++a)
    if(pose.find(Motion::Rotation, a))
      free.push_back(a);
    else {
      lacks   = lacks || std::abs(want[a]) > kLacking;
      want[a] = 0.0f;
    }
  if(!lacks || free.empty())
    return want;
  const glm::vec3 side = directionOf(glm::cross(dir, std::abs(dir.y) < kNearlyUp ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
  const glm::vec3 aim     = goal * dir;
  const glm::vec3 sideAim = goal * side;
  using Residual          = std::array<double, 6>;
  const auto residual     = [&](const glm::vec3& v) {
    const glm::quat q = localTurn(bone, v);
    const glm::vec3 a = q * dir - aim, b = (q * side - sideAim) * kRollWeight;
    return Residual{a.x, a.y, a.z, b.x, b.y, b.z};
  };
  const size_t n = free.size();
  for(int step = 0; step < kFitSteps; ++step) {
    const Residual r0 = residual(want);
    // the residual's slope by each axis it has (per degree)
    std::vector<Residual> slope(n);
    for(size_t k = 0; k < n; ++k) {
      glm::vec3 v = want;
      v[free[k]] += kFitNudge;
      slope[k] = residual(v);
      for(size_t i = 0; i < r0.size(); ++i)
        slope[k][i] = (slope[k][i] - r0[i]) / double(kFitNudge);
    }
    // (JᵀJ + λ) δ = -Jᵀr, at most three unknowns
    std::array<std::array<double, kAxes + 1>, kAxes> m{};
    for(size_t k = 0; k < n; ++k) {
      for(size_t l = 0; l < n; ++l)
        for(size_t i = 0; i < r0.size(); ++i)
          m[k][l] += slope[k][i] * slope[l][i];
      m[k][k] += kFitDamping;
      for(size_t i = 0; i < r0.size(); ++i)
        m[k][kAxes] -= slope[k][i] * r0[i];
    }
    for(size_t k = 0; k < n; ++k) {
      size_t pivot = k;
      for(size_t l = k + 1; l < n; ++l)
        if(std::abs(m[l][k]) > std::abs(m[pivot][k]))
          pivot = l;
      std::swap(m[k], m[pivot]);
      if(std::abs(m[k][k]) < kSingular)
        return want;
      for(size_t l = 0; l < n; ++l)
        if(l != k) {
          const double f = m[l][k] / m[k][k];
          for(size_t c = k; c <= kAxes; ++c)
            m[l][c] -= f * m[k][c];
        }
    }
    double most = 0.0;
    for(size_t k = 0; k < n; ++k) {
      const double move = std::clamp(m[k][kAxes] / m[k][k], -kFitLargestStep, kFitLargestStep);
      want[free[k]] += float(move);
      most = std::max(most, std::abs(move));
    }
    if(most < kFitDone)
      break;
  }
  return want;
}

// The family a skeleton's names say it is (the old rig::identify): Genesis 9 by its underscored sides,
// Genesis 3 by its heel, Genesis 3 or 8 by Bend and Twist limbs or a lower and upper trunk, Genesis 2 by
// its plain thigh
enum class Family : uint8_t { Unknown, Genesis2, Genesis3, Genesis3or8, Genesis9 };
Family familyOf(std::span<const std::string> bones) {
  bool underscored = false, heel = false, bendTwist = false, plain = false;
  for(const std::string& bone : bones) {
    const std::string name = lower(bone);
    const bool        side = name.size() > 1 && (name[0] == 'l' || name[0] == 'r');
    if(side && name[1] == '_') {
      const std::string_view part = std::string_view(name).substr(2);
      for(const std::string_view limb : {"thigh", "shin", "foot", "upperarm", "forearm", "hand"})
        underscored = underscored || part.starts_with(limb);
    }
    if(side) {
      const std::string_view part = std::string_view(name).substr(1);
      heel                        = heel || part == "heel";
      plain                       = plain || part == "thigh";
      for(const std::string_view limb : {"thigh", "shldr", "forearm"})
        for(const std::string_view how : {"bend", "twist"})
          bendTwist = bendTwist || part == std::string(limb) + std::string(how);
    }
    for(const std::string_view trunk : {"abdomen", "chest", "neck"})
      for(const std::string_view where : {"lower", "upper"})
        bendTwist = bendTwist || name == std::string(trunk) + std::string(where);
  }
  return underscored ? Family::Genesis9 :
         heel        ? Family::Genesis3 :
         bendTwist   ? Family::Genesis3or8 :
         plain       ? Family::Genesis2 :
                       Family::Unknown;
}
}  // namespace

BoneName readBoneName(std::string_view name) {
  BoneName         out;
  std::string_view rest   = name;
  const auto       caseOf = [](char c) { return std::isupper(static_cast<unsigned char>(c)) || c == '_'; };
  // "left"/"right" in any case before a letter or an underscore
  const auto spelled = [&](std::string_view word) {
    return name.size() > word.size() && lower(name.substr(0, word.size())) == word
           && (std::isalpha(static_cast<unsigned char>(name[word.size()])) || name[word.size()] == '_');
  };
  if(name.size() > 1 && name[0] == 'l' && caseOf(name[1])) {
    out.side = 'l';
    rest     = name.substr(name.size() > 2 && name[1] == '_' ? 2 : 1);
  } else if(spelled("left")) {
    out.side = 'l';
    rest     = name.substr(name[4] == '_' ? 5 : 4);
  } else if(name.size() > 1 && name[0] == 'r' && caseOf(name[1])) {
    out.side = 'r';
    rest     = name.substr(name.size() > 2 && name[1] == '_' ? 2 : 1);
  } else if(spelled("right")) {
    out.side = 'r';
    rest     = name.substr(name[5] == '_' ? 6 : 5);
  }
  for(const char c : rest)
    if(c != '_' && c != '-' && !std::isspace(static_cast<unsigned char>(c)))
      out.token.push_back(char(std::tolower(static_cast<unsigned char>(c))));
  const auto alias = aliases().find(out.token);
  out.slot         = alias != aliases().end() ? std::string(alias->second) : out.token;
  return out;
}

std::string sourceFigureFor(std::span<const std::string> bones, std::string_view file) {
  // Genesis 3's heel tells only when nothing else does: a file naming every generation's bones (a zeroing
  // pose, an unlocker) is read by the rest
  std::vector<std::string> named;
  bool                     heel = false;
  for(const std::string& bone : bones)
    if(readBoneName(bone).token == "heel")
      heel = true;
    else
      named.push_back(bone);
  const Family      family = familyOf(named);
  const std::string path   = lower(file);
  const auto        in     = [&](std::initializer_list<std::string_view> words) {
    return std::ranges::any_of(words, [&](std::string_view word) { return contains(path, word); });
  };
  if(family == Family::Genesis9)
    return "data/DAZ 3D/Genesis 9/Base/Genesis9.dsf";
  if(family == Family::Genesis3or8) {
    if(in({"genesis 3 male", "michael 7"}))
      return "data/DAZ 3D/Genesis 3/Male/Genesis3Male.dsf";
    if(in({"genesis 3 female", "victoria 7"}))
      return "data/DAZ 3D/Genesis 3/Female/Genesis3Female.dsf";
    if(in({"genesis 8 male", "genesis 8.1 male", "michael 8", "michael8", "g8 male"}))
      return "data/DAZ 3D/Genesis 8/Male/Genesis8Male.dsf";
    if(in({"genesis 8.1 female", "8_1"}))
      return "data/DAZ 3D/Genesis 8/Female 8_1/Genesis8_1Female.dsf";
    return "data/DAZ 3D/Genesis 8/Female/Genesis8Female.dsf";
  }
  if(heel)
    return in({"genesis 3 male", "michael 7"}) ? "data/DAZ 3D/Genesis 3/Male/Genesis3Male.dsf" :
                                                 "data/DAZ 3D/Genesis 3/Female/Genesis3Female.dsf";
  if(family == Family::Genesis2)
    return in({"genesis 2 male", "michael 6"}) ? "data/DAZ 3D/Genesis 2/Male/Genesis2Male.dsf" :
                                                 "data/DAZ 3D/Genesis 2/Female/Genesis2Female.dsf";
  return {};
}

std::string sourceFigureName(std::string_view figureFile) {
  // "Genesis8_1Female.dsf": Genesis, its version, a point release after an underscore, its sex
  const size_t slash = figureFile.find_last_of('/');
  std::string  stem(figureFile.substr(slash == std::string_view::npos ? 0 : slash + 1));
  if(!stem.starts_with("Genesis") || !stem.ends_with(".dsf"))
    return "figure";
  stem = stem.substr(std::string_view("Genesis").size(), stem.size() - std::string_view("Genesis.dsf").size());
  std::string out = "Genesis ";
  size_t      at  = 0;
  while(at < stem.size() && std::isdigit(static_cast<unsigned char>(stem[at])))
    out.push_back(stem[at++]);
  if(at + 1 < stem.size() && stem[at] == '_' && std::isdigit(static_cast<unsigned char>(stem[at + 1]))) {
    out += '.';
    out.push_back(stem[at + 1]);
    at += 2;
  }
  if(at < stem.size())
    out += " " + stem.substr(at);
  return out;
}

bool namesRigBones(std::span<const std::string> bones, const PoseRig& rig) {
  const size_t own =
      size_t(std::ranges::count_if(bones, [&](const std::string& bone) { return rig.find(bone) != nullptr; }));
  return bones.empty() || own * 2 >= bones.size();
}

std::vector<BoneCurve> retargetCurves(std::span<const BoneCurve> source, const Skeleton& from, const Skeleton& to, const PoseRig& toRig) {
  std::vector<BoneCurve> out;
  if(from.bones.empty() || to.bones.empty())
    return out;
  const PoseRig fromRig = poseRigOf(from, 0, {});
  const Limbs   src(from, fromRig), dst(to, toRig);
  const auto&   sb = fromRig.bones;
  const auto&   tb = toRig.bones;
  if(src.root < 0 || dst.root < 0)
    return out;

  // each source bone's rotation channels and its moves, by axis; a channel of no bone is its root's
  using Axes = std::array<const scene::Curve*, kAxes>;
  std::vector<Axes> turns(sb.size(), Axes{}), moves(sb.size(), Axes{});
  std::set<float>   timeSet;
  for(const BoneCurve& c : source) {
    if(c.axis < 0 || c.axis >= kAxes || c.curve.keys.empty() || c.motion == Motion::Scale)
      continue;
    const PoseBone* bone = c.bone.empty() ? &sb[size_t(src.root)] : fromRig.find(c.bone);
    if(!bone)
      continue;
    const size_t b                                                    = size_t(bone - sb.data());
    (c.motion == Motion::Rotation ? turns : moves)[b][size_t(c.axis)] = &c.curve;
    for(const scene::CurveKey& key : c.curve.keys)
      timeSet.insert(key.time);
  }
  if(timeSet.empty())
    return out;
  // keys of its own between the file's where they lie far apart (a hand-keyed file's): each counted from
  // the key before, as a float stepped on stops moving at a large time
  std::vector<float> times;
  size_t             filled = 0;
  for(const float t : timeSet) {
    if(!times.empty()) {
      const double last = times.back();
      for(int64_t k = 1; filled < kMostFillerKeys; ++k, ++filled) {
        const double at = last + double(k) * double(kKeyStep);
        if(at >= double(t) - double(kKeyStep) / 2.0)
          break;
        if(const float key = float(at); key > times.back())
          times.push_back(key);
      }
    }
    times.push_back(t);
  }

  // the figure's limbs, each with its counterpart on the source
  struct Match {
    std::vector<int>         bones;      // the figure's, top first
    int                      last = -1;  // the source limb's last bone: its turn is the limb's
    std::optional<glm::quat> aim;        // an arm re-aimed from the figure's default pose onto the source's
    int                      twist = 0;  // the figure's top bone's twist axis
    glm::vec3                dir{0.0f};  // the figure's top bone's own direction at rest
  };
  std::vector<Match>   matches;
  std::vector<int>     matchOf(tb.size(), -1);
  std::vector<uint8_t> moved(sb.size(), 0);
  for(size_t b = 0; b < sb.size(); ++b)
    moved[b] = turns[b][0] || turns[b][1] || turns[b][2];
  const Limbs::Key& srcRoot     = src.slotOf[size_t(src.root)];
  const Limbs::Key& dstRoot     = dst.slotOf[size_t(dst.root)];
  const auto        counterpart = [&](const Limbs::Key& key) { return src.limb.find(key == dstRoot ? srcRoot : key); };
  for(const auto& [key, bones] : dst.limb) {
    const auto it = counterpart(key);
    if(it == src.limb.end() || key.first.empty())
      continue;
    // only what the file moves: the limb, or a bone above it the figure has nothing for (the metatarsals
    // above the toes), up to the counterpart of the figure's limb above
    bool limbMoves = std::ranges::any_of(it->second, [&](int b) { return moved[size_t(b)] != 0; });
    if(!limbMoves) {
      auto upper = src.limb.end();
      for(int above = dst.parent[size_t(bones.front())]; above >= 0 && upper == src.limb.end(); above = dst.parent[size_t(above)])
        upper = counterpart(dst.slotOf[size_t(above)]);
      for(int b = src.parent[size_t(it->second.front())]; b >= 0 && !limbMoves; b = src.parent[size_t(b)]) {
        if(upper != src.limb.end() && std::ranges::contains(upper->second, b))
          break;
        limbMoves = moved[size_t(b)] != 0;
      }
    }
    if(!limbMoves)
      continue;
    Match m{.bones = bones, .last = it->second.back()};
    // Genesis 2's arms rest level, later figures' some 45 degrees down: re-aimed onto the source's
    const glm::vec3 dt = dst.direction(bones), ds = src.direction(it->second);
    if(key.first == "upperarm" && glm::dot(dt, ds) < std::cos(glm::radians(kDefaultPoseApart))) {
      glm::quat aim = turnFromTo(dt, ds);
      // a hinge below it (an elbow) bends about an axis set a little otherwise on each: the arm rolls about
      // its new direction so the two hinges lie alike, or the hinge couldn't reach the source's bend
      for(const std::vector<int>* child : dst.below(bones)) {
        const auto                     hinge  = dst.hinge(*child);
        const auto                     other  = counterpart(dst.slotOf[size_t(child->front())]);
        const std::optional<glm::vec3> theirs = other != src.limb.end() ? src.hinge(other->second) : std::nullopt;
        if(!hinge || !theirs)
          continue;
        const glm::vec3 a = across(aim * *hinge, ds), b = across(*theirs, ds);
        if(glm::dot(a, a) > kAcross && glm::dot(b, b) > kAcross) {
          const float half = std::atan2(glm::dot(glm::cross(a, b), ds), glm::dot(a, b)) / 2.0f;
          aim              = glm::normalize(glm::quat(std::cos(half), ds * std::sin(half)) * aim);
        }
        break;
      }
      m.aim = aim;
    }
    m.twist = dst.twistAxis(bones);
    m.dir   = dst.own(bones.front());
    for(const int b : bones)
      matchOf[size_t(b)] = int(matches.size());
    matches.push_back(std::move(m));
  }

  // per figure bone, the re-aim it turns in: its own arm's, or the nearest one's above it (a hand hangs
  // from the re-aimed arm), none for the rest
  std::vector<glm::quat>              aimOf(tb.size(), glm::quat(1, 0, 0, 0));
  std::vector<uint8_t>                aimed(tb.size(), 0);
  const std::function<glm::quat(int)> aimAt = [&](int b) -> glm::quat {
    if(!aimed[size_t(b)]) {
      const int mi     = matchOf[size_t(b)];
      aimOf[size_t(b)] = mi >= 0 && matches[size_t(mi)].aim ? *matches[size_t(mi)].aim :
                         dst.parent[size_t(b)] >= 0         ? aimAt(dst.parent[size_t(b)]) :
                                                              glm::quat(1, 0, 0, 0);
      aimed[size_t(b)] = 1;
    }
    return aimOf[size_t(b)];
  };

  // per figure bone, its channels over the keys
  std::vector<std::array<std::vector<float>, kAxes>> values(tb.size());
  std::vector<glm::vec3>                             nearOf(tb.size(), glm::vec3(0.0f));
  std::vector<glm::quat>                             sWorld(sb.size()), tWorld(tb.size()), tLocal(tb.size());
  std::vector<uint8_t>                               sDone(sb.size()), tDone(tb.size());
  for(const float t : times) {
    std::ranges::fill(sDone, 0);
    std::ranges::fill(tDone, 0);
    // every source bone's turn in the body's space, parents first, its channels within their limits
    const std::function<glm::quat(int)> sw = [&](int b) -> glm::quat {
      if(sDone[size_t(b)])
        return sWorld[size_t(b)];
      const Bone& bone = src.bone(b);
      glm::vec3   deg(0.0f);
      for(int a = 0; a < kAxes; ++a) {
        float v = turns[size_t(b)][size_t(a)] ? turns[size_t(b)][size_t(a)]->at(t) : bone.channels.rotation[a];
        if(const PoseAxis* axis = sb[size_t(b)].find(Motion::Rotation, a); axis && axis->clamped)
          v = std::clamp(v, axis->min, axis->max);
        deg[a] = v;
      }
      const int p       = src.parent[size_t(b)];
      sWorld[size_t(b)] = (p >= 0 ? sw(p) : glm::quat(1, 0, 0, 0)) * localTurn(bone, deg);
      sDone[size_t(b)]  = 1;
      return sWorld[size_t(b)];
    };
    // a figure bone's local turn as it will show it: the channels it has, within their limits; the bones
    // below are solved against that, so what it can't take is made up further down
    const auto shown = [&](int b, const glm::quat& local) {
      const Bone& bone = dst.bone(b);
      glm::vec3   ch   = channelsOf(bone, local, nearOf[size_t(b)]);
      for(int a = 0; a < kAxes; ++a)
        if(const PoseAxis* axis = tb[size_t(b)].find(Motion::Rotation, a); !axis)
          ch[a] = 0.0f;
        else if(axis->clamped)
          ch[a] = std::clamp(ch[a], axis->min, axis->max);
      return localTurn(bone, ch);
    };
    // the figure's: a matched limb turned from its rest as the source's from its own (in a re-aimed arm's
    // turn); the rest as they are at rest
    const std::function<glm::quat(int)> tw = [&](int b) -> glm::quat {
      if(tDone[size_t(b)])
        return tWorld[size_t(b)];
      const int       p     = dst.parent[size_t(b)];
      const glm::quat above = p >= 0 ? tw(p) : glm::quat(1, 0, 0, 0);
      const int       mi    = matchOf[size_t(b)];
      if(mi < 0) {
        tLocal[size_t(b)] = glm::quat(1, 0, 0, 0);
        tWorld[size_t(b)] = above;
      } else if(const Match& m = matches[size_t(mi)]; b == m.bones.front()) {
        // the limb's whole turn below its parent: on its top bone, or split with its twist bone as DAZ's
        // Euler splits it (the top bone's turn but its twist, then the twist alone); a bone lacking an
        // axis takes what points it best, and what lies below makes up the rest
        const Bone&     bone  = dst.bone(b);
        const glm::quat whole = glm::normalize(glm::inverse(above) * sw(m.last) * aimAt(b));
        glm::vec3       turn  = channelsOf(bone, whole, nearOf[size_t(b)]);
        if(m.bones.size() > 1)
          turn[m.twist] = 0.0f;
        tLocal[size_t(b)] = shown(b, localTurn(bone, fitAxes(bone, tb[size_t(b)], whole, m.dir, turn)));
        // the twist bone takes the rest of what the top bone shows
        if(m.bones.size() > 1)
          tLocal[size_t(m.bones[1])] = glm::normalize(glm::inverse(tLocal[size_t(b)]) * whole);
        tWorld[size_t(b)] = above * tLocal[size_t(b)];
      } else {
        // a twist bone below the top: the twist split off it, as it shows it; none further down
        tLocal[size_t(b)] = b == m.bones[1] ? shown(b, tLocal[size_t(b)]) : glm::quat(1, 0, 0, 0);
        tWorld[size_t(b)] = above * tLocal[size_t(b)];
      }
      tDone[size_t(b)] = 1;
      return tWorld[size_t(b)];
    };
    for(size_t b = 0; b < tb.size(); ++b) {
      tw(int(b));
      if(matchOf[b] < 0)
        continue;
      // each key near the last, so a channel never jumps a turn
      nearOf[b] = channelsOf(dst.bone(int(b)), tLocal[b], nearOf[b]);
      for(int a = 0; a < kAxes; ++a)
        values[b][size_t(a)].push_back(nearOf[b][a]);
    }
  }

  const auto channel = [&](const PoseBone& bone, Motion motion, int axis, const std::vector<float>& v) {
    if(!bone.find(motion, axis))
      return;
    BoneCurve curve{.bone = bone.id, .motion = motion, .axis = axis};
    for(size_t i = 0; i < times.size() && i < v.size(); ++i)
      curve.curve.keys.push_back({.time = times[i], .value = v[i]});
    out.push_back(std::move(curve));
  };
  for(size_t b = 0; b < tb.size(); ++b)
    if(matchOf[b] >= 0)
      for(int a = 0; a < kAxes; ++a)
        channel(tb[b], Motion::Rotation, a, values[b][size_t(a)]);
  // the hip's move, as far for the figure's height as for the source's
  for(size_t b = 0; b < sb.size(); ++b) {
    if(!moves[b][0] && !moves[b][1] && !moves[b][2])
      continue;
    const Limbs::Key& slot = src.slotOf[b];
    const auto        it   = dst.limb.find(slot == srcRoot ? dstRoot : slot);
    if(it == dst.limb.end())
      continue;
    const int   target = it->second.front();
    const float hs     = src.bone(int(b)).center.y;
    const float ht     = dst.bone(target).center.y;
    const float scale  = hs > kLeastHipHeight && ht > kLeastHipHeight ? ht / hs : 1.0f;
    for(int a = 0; a < kAxes; ++a) {
      if(!moves[b][size_t(a)])
        continue;
      std::vector<float> v;
      for(const float t : times)
        v.push_back(moves[b][size_t(a)]->at(t) * scale);
      channel(tb[size_t(target)], Motion::Translation, a, v);
    }
  }
  return out;
}

}  // namespace fv::daz
