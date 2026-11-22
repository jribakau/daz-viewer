#pragma once

#include "engine/daz/pose.hpp"
#include "engine/daz/pose_clip.hpp"
#include "engine/daz/rig.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fv::daz {

/// What a bone's name says it is, read as the old app's skeleton spec read a Genesis name: its side
/// ('l', 'r' or 0), its token (lowercase, the side and separators off: "lBigToe_2" is "bigtoe2") and its
/// joint (Genesis 2, 3, 8 and 9's names for a part as one: "lShldrBend" and "l_upperarm" are both the left
/// "upperarm"; a name the table doesn't know is its token)
struct BoneName {
  char        side = 0;  ///< 'l', 'r', or 0 for a bone of the middle
  std::string token;     ///< the name lowercase, its side and separators off
  std::string slot;      ///< the joint it is, as one across the Genesis generations
};
/// What `name` says its bone is (BoneName)
BoneName readBoneName(std::string_view name);

/// The base figure (a library path, "data/DAZ 3D/Genesis 8/Female/Genesis8Female.dsf") whose skeleton a
/// pose file naming `bones` was made for: by their names (Genesis 9's underscored, Genesis 3's heel,
/// Genesis 3 and 8's Bend and Twist limbs, Genesis 2's plain thigh), then the file's path `file` for the
/// sex and version; empty when its bones are none of theirs
std::string sourceFigureFor(std::span<const std::string> bones, std::string_view file);
/// That figure as people call it ("Genesis 8 Female"); "figure" for a file it can't read
std::string sourceFigureName(std::string_view figureFile);
/// Whether most of the bones in `bones` are `rig`'s own (or there are none): a file made for it
bool namesRigBones(std::span<const std::string> bones, const PoseRig& rig);

/// A DAZ animation made for one Genesis played on another (the old app's retargetClip): `source`'s
/// channels, made for the skeleton `from` (its base figure's, at rest: the figure's own bone first), as
/// channels of `to`'s own bones (`toRig` its PoseRig). Each key is rebuilt in the body's space on the
/// source's skeleton; each of the figure's limbs (a bone and its twist bones, matched by anatomy) then
/// turns from its own rest as its counterpart turns from the source's, by the channels it has (a limb
/// split in two takes its twist on its twist bone), within their limits; an arm resting a T apart from
/// an A is re-aimed onto the source's, and the hip's move is scaled by the two hips' heights. Only the
/// limbs the file moves; a gap between its keys longer than a mocap frame gets keys of its own.
std::vector<BoneCurve> retargetCurves(std::span<const BoneCurve> source, const Skeleton& from, const Skeleton& to, const PoseRig& toRig);

}  // namespace fv::daz
