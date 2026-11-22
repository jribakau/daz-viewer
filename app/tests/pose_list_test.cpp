// The Pose tab's list, its sliders' ranges and names, and a pose as text to copy and paste
#include "app/pose_list.hpp"

#include <gtest/gtest.h>

using fv::app::PoseListGroup;
using fv::daz::Motion;
using fv::daz::PoseAxis;
using fv::daz::PoseBone;
using fv::daz::PoseGroup;
using fv::daz::PoseRig;
using fv::daz::PoseValue;
using fv::daz::ShapeValues;

namespace {
// A rig of the figure's own bone, a hip, two thighs and a bone that poses nothing
PoseRig rig() {
  const PoseAxis turn{.motion = Motion::Rotation, .axis = 0, .label = "Bend", .min = -115.0f, .max = 35.0f, .clamped = true};
  PoseRig out;
  out.bones = {
      {.bone = 0, .id = "Genesis9", .name = "Genesis9", .label = "Genesis 9", .group = PoseGroup::Figure, .axes = {turn}},
      {.bone = 1, .id = "hip", .name = "hip", .label = "Hip", .group = PoseGroup::Torso, .axes = {turn}},
      {.bone = 2, .id = "l_thigh", .name = "l_thigh", .label = "Left Thigh", .group = PoseGroup::LeftLeg, .axes = {turn}},
      {.bone = 3, .id = "r_thigh", .name = "r_thigh", .label = "Right Thigh", .group = PoseGroup::RightLeg, .axes = {turn}},
      {.bone = 4, .id = "twist", .name = "twist", .label = "Twist", .group = PoseGroup::LeftLeg}};
  return out;
}
}  // namespace

TEST(PoseList, BonesAreListedByGroupAsTheSearchAndPosedOnlyNarrowThem) {
  const PoseRig     bones = rig();
  const ShapeValues values{.pose = {{.bone = "r_thigh", .motion = Motion::Rotation, .axis = 0, .value = 10.0f}}};
  const fv::daz::PoseReading reading(values, bones);
  // every group with a bone that poses something, in the groups' order
  EXPECT_EQ(fv::app::poseList(bones, reading, "", false),
            (std::vector<PoseListGroup>{
                {PoseGroup::Figure, {0}}, {PoseGroup::Torso, {1}}, {PoseGroup::LeftLeg, {2}}, {PoseGroup::RightLeg, {3}}}));
  // by label or name, in any case
  EXPECT_EQ(fv::app::poseList(bones, reading, "THIGH", false),
            (std::vector<PoseListGroup>{{PoseGroup::LeftLeg, {2}}, {PoseGroup::RightLeg, {3}}}));
  EXPECT_EQ(fv::app::poseList(bones, reading, "l_th", false), (std::vector<PoseListGroup>{{PoseGroup::LeftLeg, {2}}}));
  EXPECT_EQ(fv::app::poseList(bones, reading, "", true), (std::vector<PoseListGroup>{{PoseGroup::RightLeg, {3}}}));
  EXPECT_TRUE(fv::app::poseList(bones, reading, "nothing", false).empty());
  EXPECT_TRUE(fv::app::poseGroupOpenAtFirst(PoseGroup::Torso, false));
  EXPECT_FALSE(fv::app::poseGroupOpenAtFirst(PoseGroup::Face, false));
  EXPECT_TRUE(fv::app::poseGroupOpenAtFirst(PoseGroup::Face, true));
}

TEST(PoseList, ASlidersRangeAndNameAreTheOldApps) {
  const PoseAxis bend{.motion = Motion::Rotation, .axis = 0, .label = "Bend", .min = -115.0f, .max = 35.0f, .clamped = true};
  const auto turned = fv::app::poseAxisRange(bend);
  EXPECT_DOUBLE_EQ(turned.min, -115.0);
  EXPECT_DOUBLE_EQ(turned.max, 35.0);
  EXPECT_DOUBLE_EQ(turned.step, 0.5);
  EXPECT_EQ(fv::app::poseAxisLabel(bend), QString::fromUtf8("Bend (°)"));
  EXPECT_EQ(fv::app::poseAxisName(bend), QString("Bend"));
  // a free channel kept to a usable slider
  const PoseAxis free{.motion = Motion::Rotation, .axis = 1};
  EXPECT_DOUBLE_EQ(fv::app::poseAxisRange(free).min, -180.0);
  EXPECT_EQ(fv::app::poseAxisLabel(free), QString::fromUtf8("Y Rotate (°)"));
  const PoseAxis move{.motion = Motion::Translation, .axis = 2};
  EXPECT_DOUBLE_EQ(fv::app::poseAxisRange(move).max, 200.0);
  EXPECT_EQ(fv::app::poseAxisLabel(move), QString("Move Z"));
  const PoseAxis scale{.motion = Motion::Scale, .axis = fv::daz::kGeneralAxis};
  EXPECT_DOUBLE_EQ(fv::app::poseAxisRange(scale).min, 0.0);
  EXPECT_DOUBLE_EQ(fv::app::poseAxisRange(scale).max, 3.0);
  EXPECT_EQ(fv::app::poseAxisRange(scale).decimals, 2);
  EXPECT_EQ(fv::app::poseAxisLabel(scale), QString("Scale"));
}

TEST(PoseList, APoseCopiedAsTextIsPastedAsItWas) {
  const std::vector<PoseValue> pose = {{.bone = "l_thigh", .motion = Motion::Rotation, .axis = 0, .value = -40.5f},
                                       {.bone = "hip", .motion = Motion::Translation, .axis = 1, .value = 3.0f},
                                       {.bone = "Genesis9", .motion = Motion::Scale, .axis = fv::daz::kGeneralAxis, .value = 1.1f}};
  const QString text = fv::app::poseText(pose);
  EXPECT_TRUE(text.contains(R"("kind":"rotation")"));
  EXPECT_EQ(fv::app::poseFromText(text), pose);
  // what isn't a pose: none; what of it isn't a value this app reads, left out
  EXPECT_FALSE(fv::app::poseFromText("hello"));
  EXPECT_FALSE(fv::app::poseFromText("[]"));
  EXPECT_EQ(fv::app::poseFromText(R"([{"bone": "hip", "kind": "rotation", "axis": "general", "value": 1},
                                      {"bone": "hip", "kind": "rotation", "axis": "x", "value": 2}])"),
            (std::vector<PoseValue>{{.bone = "hip", .motion = Motion::Rotation, .axis = 0, .value = 2.0f}}));
}
