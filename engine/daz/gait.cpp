// A figure's gaits made from its skeleton: an idle, a walk and a light run, each a cycle made in the
// figure's own axes and turned into its bones' channels
#include "engine/daz/gait.hpp"

#include "engine/daz/pose.hpp"
#include "engine/daz/retarget.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace fv::daz {

namespace {
// A cycle's angle, radians
constexpr float kCycleAngle = 2.0f * std::numbers::pi_v<float>;
// A DAZ figure's axes at rest
const glm::vec3 kUp(0.0f, 1.0f, 0.0f);
const glm::vec3 kAhead(0.0f, 0.0f, 1.0f);
const glm::vec3 kLeft(1.0f, 0.0f, 0.0f);
const glm::vec3 kDown(0.0f, -1.0f, 0.0f);
const glm::quat kStill(1.0f, 0.0f, 0.0f, 0.0f);

// What a gait's clip is called on a figure in place of a file's library path
constexpr std::string_view kGaitAssetPrefix    = "fv:gait/";
constexpr std::string_view kGaitIds[kGaits]    = {"idle", "walk", "run"};
constexpr std::string_view kGaitLabels[kGaits] = {"Idle", "Walk", "Light run"};
// How long a cycle lasts at its own pace, seconds: the idle two breaths of 4 s and its weight shifted over
// and back once; a relaxed walk of some 115 steps a minute; a jog of some 165
constexpr float kGaitCycles[kGaits] = {8.0f, 1.05f, 0.72f};

// The heel's sole behind the ankle, as a share of the ankle's reach to the ball of the foot: a foot's
// heel stands some 5 cm behind its ankle, its ball 13 cm ahead
constexpr float kHeelBehind = 0.4f;
// The toes' tip past the ball, as a share of the ankle's reach to the ball, where the figure has no
// toes' bone to say
constexpr float kTipBeyondBall = 0.35f;
// The shortest a vector may be and still have a direction, and an arc's sine below which two directions
// are one
constexpr float kShortest = 1e-6f;
// A direction this close to straight along x is crossed with y, not with x, for a side of it
constexpr float kNearlyX = 0.9f;

// A walk's or a run's numbers, over a leg's cycle from its heel striking (its phase 0): degrees, but
// where said. A leg's are its own phase; the left leg's is the cycle's, the right's half a cycle on.
struct Stride {
  float stance;          // share of the cycle the foot is down
  float flatFrom;        // the share it is flat on the floor from (its heel down, its toes come down)
  float flatTo;          // and until (its heel rises)
  float thighFront;      // the thigh forward of upright as the heel strikes
  float thighBack;       // and behind it at its furthest, at `backAt`
  float backAt;          // the share of the cycle the thigh is furthest back
  float swingSlope;      // how much of the stance's sweep the swing keeps as it leaves (0: it stops and turns)
  float swingPeak;       // the share of the cycle the swinging thigh is furthest forward
  float swingOvershoot;  // and how far past thighFront, before it settles back for the heel's strike
  float kneeLeast;       // the knee's least bend
  float kneeLoad;        // its give as the foot takes the weight
  float kneeLoadAt;      // when it is most (share)
  float kneeLoadWidth;   // how long it lasts either side (share)
  float kneeSwing;       // its bend lifting the foot through the swing
  float kneeSwingAt;     // when it is most
  float kneeSwingWidth;  // how long it lasts either side
  float heelStrike;      // the foot's toes up as its heel strikes
  float pushOff;         // and down as it leaves the floor, on the tips of its toes (bent up as much)
  float toesClear;       // the share of the swing by which the ankle is bent as the heel will strike
  float toesBack;        // the share of the swing by which the toes are straight again
  float toeLift;         // the ankle bent up mid-swing, so the toes clear the floor as the foot passes the other
  float pelvisTurn;      // the pelvis turned to bring the leg forward
  float pelvisDrop;      // and dropped on the side whose leg swings
  float sway;            // centimetres the body shifts over the foot that is down
  float lean;            // the spine leant forward
  float chestTurn;       // the chest turned against the pelvis
  float armSwing;        // each arm swung forward and back of `armForward`
  float armForward;      // where it swings about, forward of hanging straight
  float armOut;          // the arms held out from the body
  float elbow;           // the elbows' bend
  float elbowSwing;      // and more of it with the arm forward
  float flight;          // centimetres the body rises off the floor between steps (a run's)
};
// A relaxed walk, as a gait lab's averages have it (the thigh some 20 degrees either side of upright,
// the knee's 15 degree give and 60 degree swing, the foot down six tenths of the cycle, its heel rising
// at a third, off the floor on its toes at 50 degrees), its arms and spine eyeballed
constexpr Stride kWalk{.stance         = 0.6f,
                       .flatFrom       = 0.08f,
                       .flatTo         = 0.34f,
                       .thighFront     = 24.0f,
                       .thighBack      = -21.0f,
                       .backAt         = 0.5f,
                       .swingSlope     = 0.6f,
                       .swingPeak      = 0.87f,
                       .swingOvershoot = 4.0f,
                       .kneeLeast      = 4.0f,
                       .kneeLoad       = 14.0f,
                       .kneeLoadAt     = 0.13f,
                       .kneeLoadWidth  = 0.13f,
                       .kneeSwing      = 56.0f,
                       .kneeSwingAt    = 0.72f,
                       .kneeSwingWidth = 0.26f,
                       .heelStrike     = 22.0f,
                       .pushOff        = 50.0f,
                       .toesClear      = 0.5f,
                       .toesBack       = 0.3f,
                       .toeLift        = 8.0f,
                       .pelvisTurn     = 5.0f,
                       .pelvisDrop     = 4.0f,
                       .sway           = 2.0f,
                       .lean           = 3.0f,
                       .chestTurn      = 5.0f,
                       .armSwing       = 16.0f,
                       .armForward     = 4.0f,
                       .armOut         = 9.0f,
                       .elbow          = 14.0f,
                       .elbowSwing     = 10.0f,
                       .flight         = 0.0f};
// A light run, a jog: the foot down under four tenths of the cycle and landing nearer flat, the knee
// bent more throughout, the body leant forward and off the floor between steps, the arms bent and
// swung harder
constexpr Stride kRun{.stance         = 0.38f,
                      .flatFrom       = 0.05f,
                      .flatTo         = 0.22f,
                      .thighFront     = 30.0f,
                      .thighBack      = -20.0f,
                      .backAt         = 0.32f,
                      .swingSlope     = 0.5f,
                      .swingPeak      = 0.85f,
                      .swingOvershoot = 6.0f,
                      .kneeLeast      = 9.0f,
                      .kneeLoad       = 28.0f,
                      .kneeLoadAt     = 0.16f,
                      .kneeLoadWidth  = 0.16f,
                      .kneeSwing      = 92.0f,
                      .kneeSwingAt    = 0.63f,
                      .kneeSwingWidth = 0.31f,
                      .heelStrike     = 7.0f,
                      .pushOff        = 45.0f,
                      .toesClear      = 0.5f,
                      .toesBack       = 0.25f,
                      .toeLift        = 0.0f,
                      .pelvisTurn     = 7.0f,
                      .pelvisDrop     = 3.0f,
                      .sway           = 1.0f,
                      .lean           = 8.0f,
                      .chestTurn      = 9.0f,
                      .armSwing       = 30.0f,
                      .armForward     = 14.0f,
                      .armOut         = 13.0f,
                      .elbow          = 80.0f,
                      .elbowSwing     = 12.0f,
                      .flight         = 3.5f};
// How far ahead of the swinging leg's lift the pelvis drops most, as a share of the cycle: at the first
// sixth of the stance, as the other foot leaves the floor
constexpr float kDropLead = 0.1f;
// How much of the spine's lean the neck and head take back, so the eyes look ahead rather than down
constexpr float kHeadLevel = 0.8f;

// Standing at ease, the idle's numbers: degrees but where said, over its loop
struct Ease {
  float breaths;       // breaths a loop
  float sway;          // centimetres the weight shifts to each side, once a loop
  float drop;          // the pelvis dropped on the side the weight leaves
  float knee;          // the knees' bend
  float relax;         // and more of it in the knee the weight leaves
  float relaxedThigh;  // the share of that knee's bend its thigh comes forward, keeping its foot down
  float lean;          // the spine leant forward
  float upright;       // the share of the pelvis's drop the spine takes back, the shoulders level
  float breath;        // the upper spine straightened with a breath in
  float shrug;         // the collars raised with it
  float look;          // the head turned to each side, once a loop
  float lookLead;      // where in the loop it looks furthest left (share)
  float nod;           // the head lifted with a breath in
  float armOut;        // the arms held out from the body
  float armForward;    // and forward of hanging straight
  float elbow;         // the elbows' bend
  float elbowBreath;   // and more of it with a breath in
};
// Weight on one leg and then the other, breathing slowly, the head now and then turned: small enough
// that a figure stands as posed for a still, alive enough to stand in a played scene
constexpr Ease kEase{.breaths      = 2.0f,
                     .sway         = 1.4f,
                     .drop         = 2.0f,
                     .knee         = 3.0f,
                     .relax        = 6.0f,
                     .relaxedThigh = 0.5f,
                     .lean         = 1.5f,
                     .upright      = 0.6f,
                     .breath       = 0.8f,
                     .shrug        = 0.8f,
                     .look         = 4.0f,
                     .lookLead     = 0.3f,
                     .nod          = 1.0f,
                     .armOut       = 6.0f,
                     .armForward   = 3.0f,
                     .elbow        = 12.0f,
                     .elbowBreath  = 2.0f};

// The left and right of a joint that has both
struct Sided {
  GaitJoint left, right;
  GaitJoint of(int side) const { return side == 0 ? left : right; }
};
constexpr Sided kCollar{GaitJoint::CollarL, GaitJoint::CollarR};
constexpr Sided kUpperArm{GaitJoint::UpperArmL, GaitJoint::UpperArmR};
constexpr Sided kForearm{GaitJoint::ForearmL, GaitJoint::ForearmR};
constexpr Sided kHand{GaitJoint::HandL, GaitJoint::HandR};
constexpr Sided kThigh{GaitJoint::ThighL, GaitJoint::ThighR};
constexpr Sided kShin{GaitJoint::ShinL, GaitJoint::ShinR};
constexpr Sided kFoot{GaitJoint::FootL, GaitJoint::FootR};
constexpr Sided kToes{GaitJoint::ToesL, GaitJoint::ToesR};
// Each side's sign along the figure's left: its left +1, its right -1
constexpr float     kSideSign[2] = {1.0f, -1.0f};
constexpr GaitJoint kSpine[]     = {GaitJoint::Spine1, GaitJoint::Spine2, GaitJoint::Spine3, GaitJoint::Spine4};
constexpr GaitJoint kNeckHead[]  = {GaitJoint::Neck1, GaitJoint::Neck2, GaitJoint::Head};
// The gait joints a figure must have to walk
constexpr GaitJoint kNeeded[] = {GaitJoint::Hip,   GaitJoint::ThighL, GaitJoint::ThighR, GaitJoint::ShinL,
                                 GaitJoint::ShinR, GaitJoint::FootL,  GaitJoint::FootR};

// Each gait joint as a bone's name says it (retarget.hpp's BoneName: its joint across the Genesis
// generations, and its side)
struct Slot {
  GaitJoint        joint;
  std::string_view slot;
  char             side;
};
constexpr Slot kSlots[] = {
    {GaitJoint::Hip, "hip", 0},
    {GaitJoint::Pelvis, "pelvis", 0},
    {GaitJoint::Spine1, "spine1", 0},
    {GaitJoint::Spine2, "spine2", 0},
    {GaitJoint::Spine3, "spine3", 0},
    {GaitJoint::Spine4, "spine4", 0},
    {GaitJoint::Neck1, "neck1", 0},
    {GaitJoint::Neck2, "neck2", 0},
    {GaitJoint::Head, "head", 0},
    {GaitJoint::CollarL, "collar", 'l'},
    {GaitJoint::CollarR, "collar", 'r'},
    {GaitJoint::UpperArmL, "upperarm", 'l'},
    {GaitJoint::UpperArmR, "upperarm", 'r'},
    {GaitJoint::ForearmL, "forearm", 'l'},
    {GaitJoint::ForearmR, "forearm", 'r'},
    {GaitJoint::HandL, "hand", 'l'},
    {GaitJoint::HandR, "hand", 'r'},
    {GaitJoint::ThighL, "thigh", 'l'},
    {GaitJoint::ThighR, "thigh", 'r'},
    {GaitJoint::ShinL, "shin", 'l'},
    {GaitJoint::ShinR, "shin", 'r'},
    {GaitJoint::FootL, "foot", 'l'},
    {GaitJoint::FootR, "foot", 'r'},
    {GaitJoint::ToesL, "toes", 'l'},
    {GaitJoint::ToesR, "toes", 'r'},
};

// A turn about one of the figure's axes, degrees. flex: a hanging limb forward, a foot's toes up, an
// upright bone back; turn: the front toward the figure's left; tilt: its left side up, a hanging limb's
// end toward its left
glm::quat flex(float degrees) {
  return glm::angleAxis(glm::radians(degrees), -kLeft);
}
glm::quat turn(float degrees) {
  return glm::angleAxis(glm::radians(degrees), kUp);
}
glm::quat tilt(float degrees) {
  return glm::angleAxis(glm::radians(degrees), kAhead);
}

// `x`'s part past the last whole number
float fraction(float x) {
  return x - std::floor(x);
}
// From 0 to 1 as `u` goes from 0 to 1, slow at both ends
float ease(float u) {
  return 0.5f - 0.5f * std::cos(std::numbers::pi_v<float> * std::clamp(u, 0.0f, 1.0f));
}
// A raised cosine of height 1 at `at` (a share of the cycle), 0 `width` either side of it, round the cycle
float bump(float phase, float at, float width) {
  const float off = std::abs(fraction(phase - at + 0.5f) - 0.5f);
  return off >= width ? 0.0f : 0.5f + 0.5f * std::cos(std::numbers::pi_v<float> * off / width);
}

// The shortest turn from unit vector `a` to unit vector `b`; straight back, a half turn about one across
glm::quat turnFromTo(const glm::vec3& a, const glm::vec3& b) {
  const float along = glm::dot(a, b);
  if(along < -1.0f + kShortest) {
    const glm::vec3 side = glm::normalize(glm::cross(a, std::abs(a.x) < kNearlyX ? kLeft : kUp));
    return glm::angleAxis(std::numbers::pi_v<float>, side);
  }
  return glm::normalize(glm::quat(1.0f + along, glm::cross(a, b)));
}

// A vector's direction; `fallback` for one too short to have one
glm::vec3 directionOr(const glm::vec3& v, const glm::vec3& fallback) {
  const float length = glm::length(v);
  return length > kShortest ? v / length : fallback;
}

// How far apart the thigh's pitch is read to find its slope where the stance meets the swing, a share
// of the cycle: a hundredth of a 1 s cycle's millisecond, far below the curves' bends
constexpr float kSlopeStep = 1e-4f;

// A leg's motion through a walk's or a run's cycle, from its heel's strike (its phase). Over the stance
// the thigh is solved so the ankle passes under the hip at an even pace (as the foot is down the knee
// gives and straightens again, which with the thigh swung evenly would stall the ankle and slide the
// foot); through the swing it is brought forward on Hermite curves, past its strike and back, that meet
// the stance's slopes at both ends.
class LegCycle {
public:
  LegCycle(const Stride& stride, const GaitRig::Leg& leg, int side)
      : m_s(stride)
      , m_leg(leg)
      , m_side(side) {
    m_start  = hipAhead(0.0f) + reach(m_s.thighFront, knee(0.0f));
    m_end    = hipAhead(m_s.backAt) + reach(m_s.thighBack, knee(m_s.backAt));
    m_leave  = (thigh(m_s.backAt - kSlopeStep) - m_s.thighBack) / -kSlopeStep * m_s.swingSlope;
    m_strike = (thigh(kSlopeStep) - m_s.thighFront) / kSlopeStep;
  }

  // The thigh's pitch forward of upright
  float thigh(float phase) const {
    const Stride& s = m_s;
    if(phase < s.backAt) {
      const float ahead = m_start + (m_end - m_start) * phase / s.backAt;  // the ankle's, of the pelvis
      return thighFor(ahead - hipAhead(phase), knee(phase));
    }
    const float peak = s.thighFront + s.swingOvershoot;
    if(phase < s.swingPeak)
      return hermite(s.thighBack, m_leave, peak, 0.0f, (phase - s.backAt) / (s.swingPeak - s.backAt), s.swingPeak - s.backAt);
    return hermite(peak, 0.0f, s.thighFront, m_strike, (phase - s.swingPeak) / (1.0f - s.swingPeak), 1.0f - s.swingPeak);
  }
  // The knee's bend: its least, its give as the foot takes the weight, its swing
  float knee(float phase) const {
    const Stride& s = m_s;
    return s.kneeLeast + s.kneeLoad * bump(phase, s.kneeLoadAt, s.kneeLoadWidth)
           + s.kneeSwing * bump(phase, s.kneeSwingAt, s.kneeSwingWidth);
  }
  // The shin's pitch forward of upright: the thigh's less the knee's bend
  float shin(float phase) const { return thigh(phase) - knee(phase); }
  // The foot's pitch (toes up +): down from the heel's strike to flat, flat, rolled up onto its toes
  // until it leaves the floor; through the swing it hangs from the shin, the ankle going from how it left
  // the floor to how the heel will strike, bent up between them so the toes clear the floor
  float foot(float phase) const {
    const Stride& s = m_s;
    if(phase < s.flatFrom)
      return s.heelStrike * (1.0f - ease(phase / s.flatFrom));
    if(phase < s.flatTo)
      return 0.0f;
    if(phase < s.stance)
      return -s.pushOff * ease((phase - s.flatTo) / (s.stance - s.flatTo));
    const float swing   = (phase - s.stance) / (1.0f - s.stance);
    const float leaving = -s.pushOff - shin(s.stance);  // the ankle as the toes leave the floor
    const float landing = s.heelStrike - shin(1.0f);    // and as the heel will strike
    return shin(phase) + leaving + (landing - leaving) * ease(swing / s.toesClear)
           + s.toeLift * std::sin(std::numbers::pi_v<float> * swing);
  }
  // How far the toes are bent up from the foot: flat on the floor while the heel is up, then
  // straightening through the start of the swing
  float toes(float phase) const {
    const Stride& s = m_s;
    if(phase < s.stance)
      return std::max(0.0f, -foot(phase));
    return s.pushOff * (1.0f - ease((phase - s.stance) / (1.0f - s.stance) / s.toesBack));
  }

private:
  // The ankle's reach ahead of the hip joint with the thigh and the knee so, centimetres
  float reach(float thighDeg, float kneeDeg) const {
    return m_leg.thigh * std::sin(glm::radians(thighDeg)) + m_leg.shin * std::sin(glm::radians(thighDeg - kneeDeg));
  }
  // The thigh's pitch that puts the ankle `ahead` of the hip joint with the knee bent `kneeDeg`
  float thighFor(float ahead, float kneeDeg) const {
    const float k = glm::radians(kneeDeg);
    const float a = m_leg.thigh + m_leg.shin * std::cos(k), b = -m_leg.shin * std::sin(k);
    return glm::degrees(std::asin(std::clamp(ahead / std::sqrt(a * a + b * b), -1.0f, 1.0f)) - std::atan2(b, a));
  }
  // The hip joint's reach ahead of the pelvis as it turns with the cycle, at the leg's phase
  float hipAhead(float phase) const {
    const float turnDeg = -m_s.pelvisTurn * std::cos(kCycleAngle * (phase - 0.5f * float(m_side)));
    const float turned  = glm::radians(turnDeg);
    return -m_leg.hip.x * std::sin(turned) + m_leg.hip.y * std::cos(turned);
  }
  // A cubic Hermite curve from `from` to `to` over `u` 0 to 1, its slopes (a share of the cycle's) at the
  // ends over a span `span` of the cycle
  static float hermite(float from, float fromSlope, float to, float toSlope, float u, float span) {
    const float u2 = u * u, u3 = u2 * u;
    return (2.0f * u3 - 3.0f * u2 + 1.0f) * from + (u3 - 2.0f * u2 + u) * fromSlope * span
           + (3.0f * u2 - 2.0f * u3) * to + (u3 - u2) * toSlope * span;
  }

  const Stride&       m_s;
  const GaitRig::Leg& m_leg;
  int                 m_side   = 0;
  float               m_start  = 0.0f;  // the ankle's reach ahead of the pelvis as the heel strikes
  float               m_end    = 0.0f;  // and as the thigh is furthest back
  float               m_leave  = 0.0f;  // the thigh's slope into the swing
  float               m_strike = 0.0f;  // and out of it, into the stance
};
// How far a run's body is off the floor at the cycle's `phase`, as a share of its flight: a sine over
// the time neither foot is down (after either leaves the floor, before the other strikes)
float flightAt(const Stride& s, float phase) {
  const float half = 0.5f;
  if(s.stance >= half)
    return 0.0f;
  const float since = std::fmod(fraction(phase), half);
  return since < s.stance ? 0.0f : std::sin(std::numbers::pi_v<float> * (since - s.stance) / (half - s.stance));
}

const Stride& strideOf(Gait gait) {
  return gait == Gait::Run ? kRun : kWalk;
}
}  // namespace

std::string_view gaitLabel(Gait gait) {
  return kGaitLabels[size_t(gait)];
}

std::string gaitAsset(Gait gait) {
  return std::string(kGaitAssetPrefix) + std::string(kGaitIds[size_t(gait)]);
}

std::optional<Gait> gaitOfAsset(std::string_view asset) {
  if(!asset.starts_with(kGaitAssetPrefix))
    return std::nullopt;
  const std::string_view id = asset.substr(kGaitAssetPrefix.size());
  for(size_t g = 0; g < kGaits; ++g)
    if(kGaitIds[g] == id)
      return Gait(g);
  return std::nullopt;
}

float gaitCycle(Gait gait) {
  return kGaitCycles[size_t(gait)];
}

GaitPose mixGaitPoses(const GaitPose& a, const GaitPose& b, float t) {
  GaitPose out;
  for(size_t j = 0; j < kGaitJoints; ++j)
    out.turns[j] = glm::slerp(a.turns[j], b.turns[j], t);
  out.hipMove = glm::mix(a.hipMove, b.hipMove, t);
  out.lift    = a.lift + (b.lift - a.lift) * t;
  return out;
}

std::optional<GaitRig> GaitRig::of(const Skeleton& skeleton, const PoseRig& rig, std::span<const PosedBone> shaped) {
  const auto depthOf = [&](uint32_t b) {
    int depth = 0;
    for(std::optional<uint32_t> p = skeleton.bones[b].parent; p; p = skeleton.bones[*p].parent)
      ++depth;
    return depth;
  };
  // each joint's bone: the shallowest of its kind and side (a limb's Bend, not its Twist below it)
  std::array<std::optional<uint32_t>, kGaitJoints> boneOf{};  // in the skeleton
  std::array<const PoseBone*, kGaitJoints>         poseOf{};
  for(const PoseBone& bone : rig.bones) {
    if(bone.bone >= skeleton.bones.size())
      continue;
    const BoneName name = readBoneName(bone.name.empty() ? bone.id : bone.name);
    for(const Slot& slot : kSlots) {
      if(slot.slot != name.slot || slot.side != name.side)
        continue;
      std::optional<uint32_t>& kept = boneOf[size_t(slot.joint)];
      if(!kept || depthOf(bone.bone) < depthOf(*kept)) {
        kept                       = bone.bone;
        poseOf[size_t(slot.joint)] = &bone;
      }
    }
  }
  if(std::ranges::any_of(kNeeded, [&](GaitJoint j) { return !boneOf[size_t(j)]; }))
    return std::nullopt;

  GaitRig out;
  for(size_t j = 0; j < kGaitJoints; ++j) {
    if(!boneOf[j])
      continue;
    const uint32_t b     = *boneOf[j];
    const Bone&    bone  = skeleton.bones[b];
    Joint&         joint = out.m_joints[j];
    joint.present        = true;
    joint.bone           = poseOf[j]->id;
    joint.center         = b < shaped.size() ? shaped[b].center : bone.center;
    joint.orientation    = b < shaped.size() ? shaped[b].orientation : bone.orientation;
    joint.end            = bone.end;
    joint.order          = bone.rotationOrder;
    for(const PoseAxis& axis : poseOf[j]->axes) {
      if(axis.motion == Motion::Rotation && axis.axis < 3)
        joint.rotations.push_back(axis.axis);
      else if(axis.motion == Motion::Translation && axis.axis < 3 && GaitJoint(j) == GaitJoint::Hip)
        joint.moves.push_back(axis.axis);
    }
    // the nearest gait joint above it, which comes before it (a rig that hangs one otherwise has it
    // stand from the figure)
    for(std::optional<uint32_t> p = bone.parent; p && !joint.parent; p = skeleton.bones[*p].parent)
      for(size_t k = 0; k < j; ++k)
        if(boneOf[k] == *p) {
          joint.parent = GaitJoint(k);
          break;
        }
  }
  out.m_hipHeight =
      0.5f * (out.m_joints[size_t(GaitJoint::ThighL)].center.y + out.m_joints[size_t(GaitJoint::ThighR)].center.y);
  // each hinge's bend: of the channels the figure poses of it, the one that turns it most nearly about the
  // body's hinge (a knee and the toes across the body, an elbow across its forearm and ahead), so a bend
  // lands on that channel alone; signed so it takes the shin back, the forearm forward and the toes up
  const auto hinge = [](Joint& joint, const glm::vec3& along, const glm::vec3& across, const glm::vec3& toward) {
    glm::vec3 best = across;
    float     most = -1.0f;
    for(const int axis : joint.rotations) {
      const glm::vec3 about = poseChannelAxis(joint.orientation, joint.order, glm::vec3(0.0f), axis);
      if(const float fit = std::abs(glm::dot(about, across)); fit > most) {
        most = fit;
        best = about;
      }
    }
    joint.hinge = glm::dot(glm::cross(best, along), toward) < 0.0f ? -best : best;
  };
  for(int side = 0; side < 2; ++side) {
    Joint&          shin = out.m_joints[size_t(kShin.of(side))];
    const glm::vec3 leg  = directionOr(out.m_joints[size_t(kFoot.of(side))].center - shin.center, kDown);
    hinge(shin, leg, kLeft, -kAhead);
    Joint& foot = out.m_joints[size_t(kFoot.of(side))];
    hinge(foot, directionOr((out.has(kToes.of(side)) ? out.m_joints[size_t(kToes.of(side))].center : foot.end) - foot.center, kAhead),
          kLeft, kUp);
    if(Joint& toes = out.m_joints[size_t(kToes.of(side))]; toes.present)
      hinge(toes, directionOr(toes.end - toes.center, kAhead), kLeft, kUp);
    if(Joint& fore = out.m_joints[size_t(kForearm.of(side))]; fore.present) {
      const Joint&    hand    = out.m_joints[size_t(kHand.of(side))];
      const glm::vec3 forearm = directionOr((hand.present ? hand.center : fore.end) - fore.center, kDown);
      hinge(fore, forearm, directionOr(glm::cross(forearm, kAhead), kLeft), kAhead);
    }
  }
  // each leg's lengths and where its hip joint stands about the pelvis's, for the stance's solve
  const glm::vec3 pelvis = out.m_joints[size_t(out.has(GaitJoint::Pelvis) ? GaitJoint::Pelvis : GaitJoint::Hip)].center;
  for(int side = 0; side < 2; ++side) {
    const glm::vec3 hip = out.m_joints[size_t(kThigh.of(side))].center, knee = out.m_joints[size_t(kShin.of(side))].center;
    const glm::vec3 ankle = out.m_joints[size_t(kFoot.of(side))].center;
    out.m_legs[size_t(side)] = {.thigh = glm::distance(hip, knee), .shin = glm::distance(knee, ankle), .hip = glm::vec2(hip.x - pelvis.x, hip.z - pelvis.z)};
  }
  // each foot's soles, on the floor at rest under its heel, its ball and its toes' tip
  for(int side = 0; side < 2; ++side) {
    const Joint&    foot = out.m_joints[size_t(kFoot.of(side))];
    const Joint&    toes = out.m_joints[size_t(kToes.of(side))];
    const glm::vec3 ball = toes.present ? toes.center : foot.end;
    const glm::vec3 reach = directionOr(glm::vec3(ball.x - foot.center.x, 0.0f, ball.z - foot.center.z), kAhead)
                            * std::max(glm::length(glm::vec2(ball.x - foot.center.x, ball.z - foot.center.z)), kShortest);
    const glm::vec3 tip = toes.present && glm::length(toes.end - toes.center) > kShortest ? toes.end : ball + reach * kTipBeyondBall;
    Sole& sole = out.m_soles[size_t(side)];
    sole.heel  = glm::vec3(foot.center.x, 0.0f, foot.center.z) - reach * kHeelBehind;
    sole.ball  = glm::vec3(ball.x, 0.0f, ball.z);
    sole.tip   = glm::vec3(tip.x, 0.0f, tip.z);
  }
  // what a cycle carries it: the left foot's travel behind the hip while it is flat on the floor
  for(const Gait gait : {Gait::Walk, Gait::Run}) {
    const Stride& s             = strideOf(gait);
    const float   from          = out.positions(out.pose(gait, s.flatFrom))[size_t(GaitJoint::FootL)].z;
    const float   to            = out.positions(out.pose(gait, s.flatTo))[size_t(GaitJoint::FootL)].z;
    out.m_strides[size_t(gait)] = std::max(0.0f, (from - to) / (s.flatTo - s.flatFrom));
  }
  return out;
}

float GaitRig::stride(Gait gait) const {
  return m_strides[size_t(gait)];
}

GaitPose GaitRig::pose(Gait gait, float phase) const {
  return gait == Gait::Idle ? idlePose(fraction(phase)) : stridePose(gait, fraction(phase));
}

glm::quat GaitRig::worldTurn(const GaitPose& pose, GaitJoint joint) const {
  const Joint& of = m_joints[size_t(joint)];
  return of.parent ? worldTurn(pose, *of.parent) * pose.turns[size_t(joint)] : pose.turns[size_t(joint)];
}

void GaitRig::bendHinge(GaitPose& pose, GaitJoint joint, float degrees) const {
  if(has(joint))
    pose.turns[size_t(joint)] = glm::angleAxis(glm::radians(degrees), m_joints[size_t(joint)].hinge);
}

void GaitRig::turnInFigure(GaitPose& pose, GaitJoint joint, const glm::quat& world) const {
  if(!has(joint))
    return;
  const Joint& of           = m_joints[size_t(joint)];
  pose.turns[size_t(joint)] = of.parent ? glm::normalize(glm::inverse(worldTurn(pose, *of.parent)) * world) : world;
}

void GaitRig::bendSpine(GaitPose& pose, float lean, float twist, float roll) const {
  const auto spines = std::ranges::count_if(kSpine, [&](GaitJoint j) { return has(j); });
  for(const GaitJoint j : kSpine)
    if(has(j)) {
      const float share     = 1.0f / float(spines);
      pose.turns[size_t(j)] = turn(twist * share) * tilt(roll * share) * flex(-lean * share);
    }
  // the neck and head turned back by what the spine turned, so the head looks level and ahead
  const auto above = std::ranges::count_if(kNeckHead, [&](GaitJoint j) { return has(j); });
  for(const GaitJoint j : kNeckHead)
    if(has(j)) {
      const float share     = 1.0f / float(above);
      pose.turns[size_t(j)] = turn(-twist * share) * tilt(-roll * share) * flex(lean * kHeadLevel * share);
    }
}

void GaitRig::hangArms(GaitPose& pose, const glm::vec2& swing, const glm::vec2& elbow, float out) const {
  for(int side = 0; side < 2; ++side) {
    const GaitJoint upper = kUpperArm.of(side), fore = kForearm.of(side), collar = kCollar.of(side);
    if(!has(upper))
      continue;
    const Joint&    arm  = m_joints[size_t(upper)];
    const glm::vec3 rest = directionOr((has(fore) ? m_joints[size_t(fore)].center : arm.end) - arm.center, kDown);
    // hung by the shortest turn from how it rests (a T, an A) to down and out from the body, then swung
    // forward about the shoulders' line, both in the chest's axes
    const glm::quat hang  = turnFromTo(rest, tilt(kSideSign[side] * out) * kDown);
    const GaitJoint above = has(collar) ? collar : upper;
    const glm::quat chest = m_joints[size_t(above)].parent ? worldTurn(pose, *m_joints[size_t(above)].parent) : kStill;
    // swung about the hung arm's own front and back (across it, level), so the swing needs no twist of it
    const glm::vec3 hung   = tilt(kSideSign[side] * out) * kDown;
    const glm::vec3 across = directionOr(glm::cross(hung, kAhead), -kLeft);
    turnInFigure(pose, upper, chest * glm::angleAxis(glm::radians(swing[side]), across) * hang);
    // the elbow bent forward in the hanging arm's axes
    if(has(fore))
      bendHinge(pose, fore, elbow[side]);
  }
}

GaitPose GaitRig::stridePose(Gait gait, float phase) const {
  const Stride& s = strideOf(gait);
  GaitPose      pose;
  const float   wave = std::cos(kCycleAngle * phase);  // 1 as the left heel strikes, -1 as the right's does
  // the body over the foot that is down, the pelvis turned to bring the leg forward and dropped on the
  // side whose leg swings
  pose.hipMove.x         = s.sway * std::sin(kCycleAngle * phase);
  const float pelvisTurn = -s.pelvisTurn * wave;
  const float pelvisDrop = s.pelvisDrop * std::sin(kCycleAngle * (phase + kDropLead));
  if(has(GaitJoint::Pelvis))
    pose.turns[size_t(GaitJoint::Pelvis)] = turn(pelvisTurn) * tilt(pelvisDrop);
  // each leg in its own phase; tilted so its foot stays where it was as the body sways
  const float under = -glm::degrees(std::asin(std::clamp(pose.hipMove.x / std::max(m_hipHeight, kShortest), -1.0f, 1.0f)));
  for(int side = 0; side < 2; ++side) {
    const LegCycle  leg(s, m_legs[size_t(side)], side);
    const float     legPhase = fraction(phase + 0.5f * float(side));
    const GaitJoint foot     = kFoot.of(side);
    turnInFigure(pose, kThigh.of(side), turn(pelvisTurn) * tilt(under) * flex(leg.thigh(legPhase)));
    bendHinge(pose, kShin.of(side), leg.knee(legPhase));
    // the foot level with the floor while it is down; through the swing it hangs from the shin, bent by
    // its ankle's own channel, wholly so mid-swing (a knee bent far turns the shin about its own tilted
    // axis, and a foot held level then would be twisted against its ankle's limits)
    turnInFigure(pose, foot, flex(leg.foot(legPhase)));
    if(legPhase >= s.stance) {
      const float     swing = (legPhase - s.stance) / (1.0f - s.stance);
      const glm::quat hung =
          glm::angleAxis(glm::radians(leg.foot(legPhase) - leg.shin(legPhase)), m_joints[size_t(foot)].hinge);
      pose.turns[size_t(foot)] = glm::slerp(pose.turns[size_t(foot)], hung, std::sin(std::numbers::pi_v<float> * swing));
    }
    bendHinge(pose, kToes.of(side), leg.toes(legPhase));
  }
  pose.lift = s.flight * flightAt(s, phase);
  // the chest turned against the pelvis, the arms swung against the legs
  bendSpine(pose, s.lean, s.chestTurn * wave, 0.0f);
  const glm::vec2 forward(-wave, wave);  // each arm's: forward as the other side's leg is
  hangArms(pose, glm::vec2(s.armForward) + s.armSwing * forward,
           glm::vec2(s.elbow) + s.elbowSwing * (0.5f + 0.5f * forward), s.armOut);
  return pose;
}

GaitPose GaitRig::idlePose(float phase) const {
  const Ease& e = kEase;
  GaitPose    pose;
  const float breath = std::sin(kCycleAngle * e.breaths * phase);  // 1 breathed in
  const float shift  = std::sin(kCycleAngle * phase);              // 1 its weight over its left foot
  pose.hipMove.x     = e.sway * shift;
  const float drop   = e.drop * shift;
  if(has(GaitJoint::Pelvis))
    pose.turns[size_t(GaitJoint::Pelvis)] = tilt(drop);
  const float under = -glm::degrees(std::asin(std::clamp(pose.hipMove.x / std::max(m_hipHeight, kShortest), -1.0f, 1.0f)));
  for(int side = 0; side < 2; ++side) {
    // the knee the weight leaves bent, its thigh forward so its foot stays down
    const float knee = e.knee + e.relax * std::max(0.0f, -kSideSign[side] * shift);
    turnInFigure(pose, kThigh.of(side), tilt(under) * flex(knee * e.relaxedThigh));
    bendHinge(pose, kShin.of(side), knee);
    turnInFigure(pose, kFoot.of(side), kStill);
    turnInFigure(pose, kToes.of(side), kStill);
  }
  bendSpine(pose, e.lean, 0.0f, -drop * e.upright);
  // a breath in straightens the upper spine and lifts the collars and the head
  for(const GaitJoint j : {GaitJoint::Spine3, GaitJoint::Spine4})
    if(has(j))
      pose.turns[size_t(j)] = pose.turns[size_t(j)] * flex(e.breath * breath);
  for(int side = 0; side < 2; ++side)
    if(has(kCollar.of(side)))
      pose.turns[size_t(kCollar.of(side))] = tilt(kSideSign[side] * e.shrug * breath);
  if(has(GaitJoint::Head))
    pose.turns[size_t(GaitJoint::Head)] =
        pose.turns[size_t(GaitJoint::Head)] * turn(e.look * std::sin(kCycleAngle * (phase + e.lookLead))) * flex(e.nod * breath);
  hangArms(pose, glm::vec2(e.armForward), glm::vec2(e.elbow + e.elbowBreath * breath), e.armOut);
  return pose;
}

std::array<glm::quat, kGaitJoints> GaitRig::worldTurns(const GaitPose& pose) const {
  std::array<glm::quat, kGaitJoints> world;
  for(size_t j = 0; j < kGaitJoints; ++j) {
    const Joint& joint = m_joints[j];
    world[j]           = joint.parent ? world[size_t(*joint.parent)] * pose.turns[j] : pose.turns[j];
  }
  return world;
}

std::array<glm::vec3, kGaitJoints> GaitRig::positions(const GaitPose& pose) const {
  const std::array<glm::quat, kGaitJoints> world = worldTurns(pose);
  std::array<glm::vec3, kGaitJoints>       at{};
  for(size_t j = 0; j < kGaitJoints; ++j) {
    const Joint& joint = m_joints[j];
    if(!joint.present)
      continue;
    // what hangs from no gait joint stands from the figure, the hip's move with it
    if(!joint.parent)
      at[j] = joint.center + pose.hipMove;
    else {
      const size_t p = size_t(*joint.parent);
      at[j]          = at[p] + world[p] * (joint.center - m_joints[p].center);
    }
  }
  return at;
}

float GaitRig::lowestSole(const GaitPose& pose) const {
  const std::array<glm::quat, kGaitJoints> world = worldTurns(pose);
  const std::array<glm::vec3, kGaitJoints> at    = positions(pose);
  float                                    low   = std::numeric_limits<float>::max();
  for(int side = 0; side < 2; ++side) {
    const size_t foot = size_t(kFoot.of(side)), toes = size_t(kToes.of(side));
    const Sole&  sole = m_soles[size_t(side)];
    const auto   on = [&](size_t j, const glm::vec3& point) { return at[j] + world[j] * (point - m_joints[j].center); };
    low =
        std::min({low, on(foot, sole.heel).y, on(foot, sole.ball).y, on(m_joints[toes].present ? toes : foot, sole.tip).y});
  }
  return low;
}

GaitPose GaitRig::grounded(GaitPose pose) const {
  pose.hipMove.y = 0.0f;
  pose.hipMove.y = pose.lift - lowestSole(pose);
  return pose;
}

std::vector<PoseValue> GaitRig::values(const GaitPose& pose) const {
  std::vector<PoseValue> out;
  for(size_t j = 0; j < kGaitJoints; ++j) {
    const Joint& joint = m_joints[j];
    if(!joint.present)
      continue;
    const glm::vec3 rotation = poseRotationOf(glm::mat3_cast(pose.turns[j]), joint.orientation, joint.order, glm::vec3(0.0f));
    for(const int axis : joint.rotations)
      out.push_back({.bone = joint.bone, .motion = Motion::Rotation, .axis = axis, .value = rotation[axis]});
    for(const int axis : joint.moves)
      out.push_back({.bone = joint.bone, .motion = Motion::Translation, .axis = axis, .value = pose.hipMove[axis]});
  }
  return out;
}

FigureClip GaitRig::clip(Gait gait, float fps) const {
  const float cycle = gaitCycle(gait);
  const int   keys  = std::max(2, int(std::lround(cycle * fps)));
  FigureClip  out{.duration = cycle, .animated = true};
  for(int k = 0; k < keys; ++k) {
    const float                  time   = cycle * float(k) / float(keys);
    const std::vector<PoseValue> values = this->values(grounded(pose(gait, float(k) / float(keys))));
    // the same channels each key, in the same order
    if(out.bones.empty())
      for(const PoseValue& value : values)
        out.bones.push_back({.bone = value.bone, .motion = value.motion, .axis = value.axis});
    for(size_t c = 0; c < values.size() && c < out.bones.size(); ++c)
      out.bones[c].curve.keys.push_back({.time = time, .value = values[c].value});
  }
  // the loop's end its start, so it plays round without a seam
  for(BoneCurve& curve : out.bones)
    curve.curve.keys.push_back({.time = cycle, .value = curve.curve.keys.front().value});
  return out;
}

}  // namespace fv::daz
