#pragma once

#include "engine/daz/pose.hpp"

#include <QString>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fv::app {

/// A group of the Pose tab's tree and the bones it lists, by their place in daz::PoseRig::bones
struct PoseListGroup {
  daz::PoseGroup        group = daz::PoseGroup::Other;
  std::vector<uint32_t> bones;
  bool                  operator==(const PoseListGroup&) const = default;
};

/// The bones of `rig` the Pose tab's tree lists, in their groups' order and the rig's within each
/// (the old app's PosePanel groups): those whose label or name holds `filter` (in any case), and of
/// those only the ones `values` pose when `onlyPosed`; a group with none isn't listed
std::vector<PoseListGroup> poseList(const daz::PoseRig& rig, const daz::ShapeValues& values, std::string_view filter, bool onlyPosed);

/// Whether a group of the tree is open before the user has opened or closed it: Figure and Torso (the
/// old app's), and every one while a filter or Posed only narrows the list
bool poseGroupOpenAtFirst(daz::PoseGroup group, bool narrowed);

/// A pose slider's travel and number: its ends, the step its keys and the number's arrows take, and the
/// places the number shows
struct PoseAxisRange {
  double min      = 0.0;
  double max      = 1.0;
  double step     = 1.0;
  int    decimals = 1;
};
/// The slider of `axis` (the old app's): a turn's within half a turn either way, in half degrees; a
/// move's within 2 m either way, in millimetres; a scale's 0 to 3, in hundredths; each within its limits
PoseAxisRange poseAxisRange(const daz::PoseAxis& axis);
/// What `axis` is called: a turn by its label ("Bend"; "X Rotate" for none), a move by its axis ("Move
/// X"), a scale ("Scale X", or "Scale" for the general one)
QString poseAxisName(const daz::PoseAxis& axis);
/// What `axis`'s slider is called (the old app's axisLabel): its name, a turn's with its unit ("Bend (°)")
QString poseAxisLabel(const daz::PoseAxis& axis);

/// A pose as text to copy (the scene file's `pose`: [{"bone", "kind", "axis", "value"}], JSON), which
/// another figure's Paste pose reads
QString poseText(const std::vector<daz::PoseValue>& pose);
/// The pose `text` holds, poseText's; none when it holds none
std::optional<std::vector<daz::PoseValue>> poseFromText(const QString& text);

}  // namespace fv::app
