#pragma once

#include "engine/daz/editable.hpp"
#include "engine/daz/rig.hpp"
#include "engine/scene/model.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fv::daz {

/// The Pose tab's groups a figure's bones are listed under (the old app's GROUP_ORDER), in that order
enum class PoseGroup : uint8_t { Figure, Torso, HeadNeck, LeftArm, RightArm, LeftLeg, RightLeg, Face, Other };
/// How many groups there are
constexpr size_t kPoseGroups = size_t(PoseGroup::Other) + 1;
/// A group's name as the Pose tab shows it ("Head & neck")
std::string_view poseGroupLabel(PoseGroup group);
/// The group a bone of `name` is listed under (the old app's pose::groupOf): the figure's own bone
/// (`root`) Figure, else by its name with its side taken off: a spine Torso, a left thigh Left leg, a
/// lip Face, what isn't known Other
PoseGroup poseGroupOf(std::string_view name, bool root);
/// Whether `name` is an eyeball's bone: Genesis' lEye, r_eye, an older figure's "Left Eye"; not a lid
bool isEyeBone(std::string_view name);
/// Each name's counterpart on the other side among `names` (its index, or -1): the name read the same
/// but for its side ("l_thigh" and "r_thigh", "lShldrBend" and "rShldrBend"); one with no side has none
std::vector<int> poseCounterparts(std::span<const std::string> names);

/// A channel of a bone the user poses: one its definition doesn't lock, with a range (the old app's
/// PoseRig: one DAZ Studio hides is posed too, a hand's Scale X)
struct PoseAxis {
  Motion      motion = Motion::Rotation;
  int         axis   = 0;  ///< 0 to 2, or kGeneralAxis for the general scale
  std::string label;       ///< its definition's ("Bend"); empty where it gives none
  float       min     = -kUnlimited;
  float       max     = kUnlimited;
  bool        clamped = false;  ///< a value is held between min and max
  bool        hidden  = false;  ///< DAZ Studio hides it among the bone's parameters (its definition's visible: false)
  float       initial = 0.0f;   ///< where the figure's files stand it: what a reset goes back to

  /// `value` as the channel takes it: within its limits where it is clamped
  float held(float value) const;
  /// Where it stands straight (DAZ's Zero Figure Pose): a rotation or a move 0, a scale 1, within its limits
  float straight() const;
};

/// A bone of a figure's own skeleton, as the Pose tab lists it
struct PoseBone {
  uint32_t                bone = 0;  ///< the rig's (EditableFigure::rig), and so the model's node bone + 1
  std::string             id, name, label;
  PoseGroup               group = PoseGroup::Other;
  bool                    face  = false;  ///< of the face rig: under the head, or a face bone by its name
  std::vector<PoseAxis>   axes;           ///< what the user poses of it; none for a bone it poses nothing of
  std::optional<uint32_t> mirror;         ///< its counterpart on the other side, in PoseRig::bones; none in the middle

  /// Its axis of `motion` about `axis`; none for one it doesn't pose
  const PoseAxis* find(Motion motion, int axis) const;
  /// Whether it poses anything DAZ Studio shows (a channel not hidden)
  bool showsAny() const;
};

/// A figure's own bones as the Pose tab lists them and a click in the view picks them: the figure's
/// skeleton under its own bone, parents first, not what its items add (a skirt's bones)
struct PoseRig {
  std::vector<PoseBone> bones;
  /// Each of the rig's bones' place in `bones`; -1 for one that isn't the figure's own
  std::vector<int32_t> ofBone;
  /// Each of the rig's bones' pick: the bone a click on what it moves picks, in `bones` (itself; the
  /// head for the face rig's; for what poses nothing DAZ Studio shows, an item's bone, or a twist beside
  /// the chain, the nearest one above that does); -1 for none (the figure's own bone)
  std::vector<int32_t> pickOf;

  /// The bone of id `idOrName`, else of that name; none for one it hasn't
  const PoseBone* find(std::string_view idOrName) const;
};

/// The bones of `rig` under `root` (the figure's own bone) that aren't `itemBones`, as PoseRig lists them
PoseRig poseRigOf(const Skeleton& rig, uint32_t root, std::span<const uint32_t> itemBones);

/// Where `values` pose channel `axis` of `bone`: their value for it (by the bone's id or name), else
/// its files' (PoseAxis::initial)
float poseValueOf(const ShapeValues& values, const PoseBone& bone, const PoseAxis& axis);
/// Whether `values` pose any channel of `bone` away from its files'
bool posed(const ShapeValues& values, const PoseBone& bone);
/// How many of `rig`'s bones `values` pose away from their files'
size_t posedCount(const ShapeValues& values, const PoseRig& rig);

/// Where a figure's pose puts every channel of its rig, read in one pass over the pose: poseValueOf of
/// each at once, for what reads the whole pose (the Pose tab, at every edit; the tools below), where
/// asking channel by channel would go over the pose once a channel
class PoseReading {
public:
  /// Where `values` pose each channel of `rig`
  PoseReading(const ShapeValues& values, const PoseRig& rig);
  /// Where channel `axis` (its place in PoseBone::axes) of bone `bone` (its place in PoseRig::bones) stands
  float value(uint32_t bone, size_t axis) const { return m_values[m_first[bone] + axis]; }
  /// Whether bone `bone` is posed away from its files'
  bool posed(uint32_t bone) const { return m_posed[bone] != 0; }
  /// How many of the rig's bones are
  size_t posedCount() const { return m_posedCount; }

private:
  std::vector<size_t>  m_first;   // each bone's first channel in m_values
  std::vector<float>   m_values;  // every channel's, bone after bone
  std::vector<uint8_t> m_posed;   // each bone's
  size_t               m_posedCount = 0;
};

/// What came of putting values on a figure's pose (applyPose)
struct PoseApplied {
  bool   changed = false;  ///< its pose changed
  size_t applied = 0;      ///< the values for channels it poses
  size_t skipped = 0;      ///< those for a bone it hasn't, that would pose it (off a rotation's 0, a scale's 1)
  size_t ignored = 0;      ///< those for a channel of its bones it doesn't pose (locked), or that pose nothing
};
/// Puts `changes` (each a bone's by its id or name) into `values`' pose, each by its bone's id: a
/// channel `rig` poses takes it within its limits where it is clamped, and one set back to its files'
/// value is no longer set; a value for anything else is left out (the old app's PoseRig::setMany)
PoseApplied applyPose(ShapeValues& values, const PoseRig& rig, std::span<const PoseValue> changes);

/// The changes that pose `rig` as `values` do but each bone back as its files stand it (the Pose
/// tab's Reset)
std::vector<PoseValue> resetChanges(const ShapeValues& values, const PoseRig& rig);
/// The changes that put `bone`'s channels back as its files stand them
std::vector<PoseValue> boneResetChanges(const ShapeValues& values, const PoseBone& bone);
/// The changes that stand every bone straight (DAZ's Zero Figure Pose: rotations and moves 0, scales
/// 1, each within its limits), but the figure's own bone, so it stays where it stands
std::vector<PoseValue> defaultPoseChanges(const ShapeValues& values, const PoseRig& rig);
/// A channel's value seen in a mirror across the figure's YZ plane: a turn about X stays, one about Y
/// or Z turns the other way, a move along X goes the other way (the old app's mirroredValue)
float mirroredValue(Motion motion, int axis, float value);
/// The changes that swap the pose's left and right: each side's bone takes its counterpart's values,
/// mirrored, and a bone in the middle its own, mirrored (the old app's Mirror)
std::vector<PoseValue> mirrorChanges(const ShapeValues& values, const PoseRig& rig);
/// The changes that pose one side as the other is posed, mirrored (DAZ's Symmetry): the right as the
/// left (`leftToRight`), or the left as the right; the middle stays
std::vector<PoseValue> symmetryChanges(const ShapeValues& values, const PoseRig& rig, bool leftToRight);
/// Every channel `rig` poses as `values` pose it, by its bone's name: what Copy pose keeps, which
/// another figure's bones of the same names take
std::vector<PoseValue> copiedPose(const ShapeValues& values, const PoseRig& rig);

/// The turn of a bone of `orientation` (degrees about its rotation order's axes) and `order` ("XYZ",
/// as DSON's rotation_order) by `rotation` (degrees about x, y and z): boneTurn's
glm::mat3 poseTurn(const glm::vec3& orientation, std::string_view order, const glm::vec3& rotation);
/// The axis, in its parent's frame, about which a change of rotation channel `axis` (0 to 2: x, y, z)
/// turns a bone of `orientation` and `order` turned by `rotation` (degrees): its order's outermost
/// channel's stays put, an inner one's turns with those outside it (a gimbal's rings)
glm::vec3 poseChannelAxis(const glm::vec3& orientation, std::string_view order, const glm::vec3& rotation, int axis);
/// The rotation (degrees about x, y and z) that turns a bone of `orientation` and `order` as `turn`
/// does: of its two Euler forms, each any number of whole turns round, the one nearest `near` (so a
/// drag past 90 or 180 degrees keeps going the same way: the old app's rotationTotals)
glm::vec3 poseRotationOf(const glm::mat3& turn, const glm::vec3& orientation, std::string_view order, const glm::vec3& near);
/// The rotation (degrees, as poseRotationOf's) that turns a bone of `orientation` and `order`, whose
/// parent stands turned by `parent` in the world, so its gaze at rest (+Z, as a figure faces) points
/// from `from` at `target`; none when the two are one point
std::optional<glm::vec3> aimRotation(const glm::vec3& orientation,
                                     std::string_view order,
                                     const glm::mat3& parent,
                                     const glm::vec3& from,
                                     const glm::vec3& target,
                                     const glm::vec3& near);

/// Each node of `model` where `pose` stands it (none: its own), the model placed by `toWorld`
std::vector<glm::mat4> nodeWorlds(const scene::Model& model, const scene::NodePose& pose, const glm::mat4& toWorld);
/// The bone a click at `hit` (in the model's space) on a figure's `model`, posed by `pose`, picks: the
/// one whose skin is strongest at the vertex nearest it (each vertex where its strongest joint moves
/// it), as PoseRig::pickOf maps it; none when nothing skinned is near enough to say
/// @return its place in `rig.bones`
std::optional<uint32_t> pickBone(const PoseRig& rig, const scene::Model& model, const scene::NodePose& pose, const glm::vec3& hit);

}  // namespace fv::daz
