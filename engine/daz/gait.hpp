#pragma once

#include "engine/daz/editable.hpp"
#include "engine/daz/pose_clip.hpp"
#include "engine/daz/rig.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fv::daz {

struct PoseRig;

/// The gaits a figure is put through: standing at ease, walking, a light run
enum class Gait : uint8_t { Idle, Walk, Run };
/// How many gaits there are
constexpr size_t kGaits = size_t(Gait::Run) + 1;
/// What a gait is called where it is listed ("Light run")
std::string_view gaitLabel(Gait gait);
/// The library path a gait's clip goes by on a figure, as a scene file names a DAZ animation's file
/// ("fv:gait/walk"): no file's, so a scene file that keeps it makes it again as it opens
std::string gaitAsset(Gait gait);
/// The gait a DAZ animation's library path names (gaitAsset's); none for a file's
std::optional<Gait> gaitOfAsset(std::string_view asset);
/// How long a cycle of `gait` lasts at its own pace, seconds: a walk's two steps, a run's, the idle's
/// breaths and its weight shifted over and back
float gaitCycle(Gait gait);

/// The joints a gait moves, found on a figure by what their bones' names say they are (a Genesis 8
/// "lShldrBend" and a Genesis 9 "l_upperarm" are both the left upper arm). Parents before children.
enum class GaitJoint : uint8_t {
  Hip,
  Pelvis,
  Spine1,
  Spine2,
  Spine3,
  Spine4,
  Neck1,
  Neck2,
  Head,
  CollarL,
  CollarR,
  UpperArmL,
  UpperArmR,
  ForearmL,
  ForearmR,
  HandL,
  HandR,
  ThighL,
  ThighR,
  ShinL,
  ShinR,
  FootL,
  FootR,
  ToesL,
  ToesR,
};
/// How many gait joints there are
constexpr size_t kGaitJoints = size_t(GaitJoint::ToesR) + 1;

/// A pose of a gait's joints: each one's turn in its parent's axes at rest (a DAZ figure's: +Y up, +Z
/// ahead, +X its left), and the hip's move
struct GaitPose {
  std::array<glm::quat, kGaitJoints> turns;                      ///< each joint's; none turned at first
  glm::vec3                          hipMove = glm::vec3(0.0f);  ///< centimetres, in the figure
  /// Centimetres a run's flight holds the body over its lowest foot (GaitRig::grounded adds it)
  float lift = 0.0f;

  GaitPose() { turns.fill(glm::quat(1.0f, 0.0f, 0.0f, 0.0f)); }
};

/// `a` and `b` mixed, `t` (0 to 1) of the way from `a` to `b`: each turn along the shorter arc
GaitPose mixGaitPoses(const GaitPose& a, const GaitPose& b, float t);

/// A figure's joints as its gaits move them: each joint's bone (the shallowest of its kind, so a Genesis
/// 8 limb's Bend and not its Twist), where it stands at rest and how its channels turn it, and the soles
/// of its feet. A gait is made in the figure's own axes (thighs swung, knees bent, feet rolled heel to
/// toe, the pelvis turned and dropped, the chest turned against it, the arms swung) and turned into each
/// bone's channels; its hip stands so the lowest foot is on the floor. Never changed once made.
class GaitRig {
public:
  /// The gait joints among `rig`'s bones (the figure's own: PoseRig's) of `skeleton`, where its shape
  /// puts them (`shaped`: daz::Shape::bones, one per skeleton bone; none: at rest)
  /// @return none for a figure without a hip, thighs, shins and feet to walk on
  static std::optional<GaitRig> of(const Skeleton& skeleton, const PoseRig& rig, std::span<const PosedBone> shaped = {});

  /// Whether the figure has `joint`
  bool has(GaitJoint joint) const { return m_joints[size_t(joint)].present; }
  /// The id of `joint`'s bone; empty for one it hasn't
  const std::string& boneOf(GaitJoint joint) const { return m_joints[size_t(joint)].bone; }
  /// How high its hip joint stands over the floor at rest, centimetres
  float hipHeight() const { return m_hipHeight; }
  /// How far a cycle of `gait` at its own pace carries the figure, centimetres: what its feet cover
  /// while they are flat on the floor, so a figure moved this far a cycle doesn't slide on them (0 for
  /// the idle, which stays where it is)
  float stride(Gait gait) const;

  /// `gait`'s pose `phase` (0 to 1) into its cycle, its feet not yet on the floor (grounded)
  GaitPose pose(Gait gait, float phase) const;
  /// `pose` with its hip raised or lowered so its lowest foot stands on the floor, and its lift above that
  GaitPose grounded(GaitPose pose) const;
  /// Each joint's turn in the figure as `pose` turns it (its parents' turns and its own)
  std::array<glm::quat, kGaitJoints> worldTurns(const GaitPose& pose) const;
  /// Where each joint stands as `pose` stands it, centimetres in the figure; one it hasn't at the origin
  std::array<glm::vec3, kGaitJoints> positions(const GaitPose& pose) const;
  /// The lowest point of its soles as `pose` stands it, centimetres over the floor
  float lowestSole(const GaitPose& pose) const;
  /// The channels of its bones that stand it as `pose` does: every rotation channel the figure poses of
  /// each joint (one `pose` doesn't turn at 0), and the hip's moves
  std::vector<PoseValue> values(const GaitPose& pose) const;
  /// A loop of `gait`, a cycle long at its own pace, as a DAZ animation's keys on its bones: `fps` keys
  /// a second, its feet on the floor, the last key the first again
  FigureClip clip(Gait gait, float fps) const;

  /// A leg as a stance solves it: its thigh's and shin's lengths (centimetres, joint to joint), and where
  /// its hip joint stands about the pelvis's (across, ahead)
  struct Leg {
    float     thigh = 0.0f;
    float     shin  = 0.0f;
    glm::vec2 hip   = glm::vec2(0.0f);
  };

private:
  /// A joint as the figure has it
  struct Joint {
    bool                     present = false;
    std::string              bone;                           // its bone's id
    glm::vec3                center      = glm::vec3(0.0f);  // its joint at rest, centimetres
    glm::vec3                end         = glm::vec3(0.0f);  // its end at rest, as its file has it
    glm::vec3                orientation = glm::vec3(0.0f);  // its axes, degrees
    std::string              order       = "XYZ";            // its rotation order
    std::vector<int>         rotations;                      // the rotation axes the figure poses of it
    std::vector<int>         moves;                          // and the move axes (the hip's)
    std::optional<GaitJoint> parent;                         // the nearest gait joint above it
    // a hinge's (a knee's, an elbow's, the toes'): the axis in its parent's at rest that its bend channel
    // turns it about, signed so a bend goes the body's way
    glm::vec3 hinge = glm::vec3(0.0f);
  };
  /// A foot's soles at rest, centimetres in the figure, on the floor: under its heel and its ball (moved
  /// by the foot), and its toes' tip (moved by the toes, where it has them)
  struct Sole {
    glm::vec3 heel = glm::vec3(0.0f), ball = glm::vec3(0.0f), tip = glm::vec3(0.0f);
  };

  GaitRig() = default;
  /// The gait pose of a walk or a run of the figure
  GaitPose stridePose(Gait gait, float phase) const;
  /// The idle's pose
  GaitPose idlePose(float phase) const;
  /// `joint`'s turn in the figure as the turns set so far in `pose` have it
  glm::quat worldTurn(const GaitPose& pose, GaitJoint joint) const;
  /// Sets `joint`'s turn in `pose` so it is turned `world` in the figure
  void turnInFigure(GaitPose& pose, GaitJoint joint, const glm::quat& world) const;
  /// Bends hinge `joint` (a knee, an elbow, the toes) `degrees` about its own bend channel's axis
  void bendHinge(GaitPose& pose, GaitJoint joint, float degrees) const;
  /// The arms hung from the chest and swung: `swing` (degrees forward of hanging straight) and `elbow`
  /// (its bend) on each side (left, right), each held `out` degrees from the body
  void hangArms(GaitPose& pose, const glm::vec2& swing, const glm::vec2& elbow, float out) const;
  /// The spine leant `lean` degrees forward and turned `twist` about the vertical, shared among its
  /// bones, the neck and head turned back so the head looks level and ahead
  void bendSpine(GaitPose& pose, float lean, float twist, float roll) const;

  std::array<Joint, kGaitJoints> m_joints{};
  std::array<Sole, 2>            m_soles{};  // left, right
  std::array<Leg, 2>             m_legs{};   // left, right
  float                          m_hipHeight = 0.0f;
  std::array<float, kGaits>      m_strides{};
};

}  // namespace fv::daz
