// A figure's bones as the Pose tab lists them, its pose's tools, the joint's turns, and the bone a click picks
#include "engine/daz/pose.hpp"

#include "engine/daz/figure.hpp"
#include "engine/io/scene_file.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>

using fv::daz::Bone;
using fv::daz::DsonFile;
using fv::daz::Motion;
using fv::daz::PoseAxis;
using fv::daz::PoseBone;
using fv::daz::PoseGroup;
using fv::daz::PoseRig;
using fv::daz::PoseValue;
using fv::daz::ShapeValues;
using fv::daz::Skeleton;

namespace {
std::shared_ptr<const DsonFile> parsed(const std::string& text) {
  auto file = DsonFile::parse({reinterpret_cast<const std::byte*>(text.data()), text.size()}, "data/figure.dsf");
  EXPECT_TRUE(file) << file.error();
  return *file;
}

void expectNear(const glm::vec3& a, const glm::vec3& b, float within = 1e-3f) {
  EXPECT_NEAR(glm::distance(a, b), 0.0f, within) << a.x << " " << a.y << " " << a.z << " vs " << b.x << " " << b.y << " " << b.z;
}

// A figure as Genesis 9 lists its channels: its own bone free, a hip that turns and moves, thighs on
// both sides (the left one's limits clamped), a hidden scale, a locked move, a head with a face rig
// (an eye, a lip) under it, and a twist bone beside the thigh, which only twists
const std::string kFigure = R"({"node_library": [
  {"id": "Genesis9", "type": "figure", "label": "Genesis 9"},
  {"id": "hip", "type": "bone", "parent": "#Genesis9", "label": "Hip", "rotation_order": "YZX",
   "rotation": [{"id": "x", "label": "X Rotate", "min": -180, "max": 180, "clamped": true},
                {"id": "y", "min": -180, "max": 180, "clamped": true}, {"id": "z", "min": -180, "max": 180, "clamped": true}],
   "translation": [{"id": "x"}, {"id": "y"}, {"id": "z"}],
   "scale": [{"id": "x", "visible": false}, {"id": "y", "visible": false}, {"id": "z", "visible": false}],
   "general_scale": {"id": "general_scale", "label": "Scale", "visible": false}},
  {"id": "l_thigh", "name": "LeftThigh", "type": "bone", "parent": "#hip", "label": "Left Thigh", "rotation_order": "YZX",
   "center_point": [{"id": "x", "value": 10}, {"id": "y", "value": 90}],
   "rotation": [{"id": "x", "label": "Bend", "min": -115, "max": 35, "clamped": true},
                {"id": "y", "label": "Twist", "min": -40, "max": 40, "clamped": 1},
                {"id": "z", "label": "Side-Side", "min": -20, "max": 85, "clamped": true}],
   "translation": [{"id": "x", "locked": true, "visible": false}, {"id": "y", "locked": true, "visible": false}, {"id": "z", "locked": true, "visible": false}],
   "scale": [{"id": "x", "visible": false}, {"id": "y", "visible": false}, {"id": "z", "visible": false}],
   "general_scale": {"id": "general_scale", "visible": false}},
  {"id": "r_thigh", "type": "bone", "parent": "#hip", "label": "Right Thigh", "rotation_order": "YZX",
   "center_point": [{"id": "x", "value": -10}, {"id": "y", "value": 90}],
   "rotation": [{"id": "x", "label": "Bend", "min": -115, "max": 35, "clamped": true},
                {"id": "y", "label": "Twist", "min": -40, "max": 40, "clamped": true},
                {"id": "z", "label": "Side-Side", "min": -85, "max": 20, "clamped": true}],
   "translation": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}],
   "scale": [{"id": "x", "visible": false}, {"id": "y", "visible": false}, {"id": "z", "visible": false}],
   "general_scale": {"id": "general_scale", "visible": false}},
  {"id": "l_thightwist1", "type": "bone", "parent": "#l_thigh", "center_point": [{"id": "x", "value": 10}, {"id": "y", "value": 70}],
   "rotation": [{"id": "x", "locked": true}, {"id": "y", "label": "Twist"}, {"id": "z", "locked": true}],
   "translation": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}],
   "scale": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}],
   "general_scale": {"id": "general_scale", "locked": true}},
  {"id": "head", "type": "bone", "parent": "#hip", "label": "Head", "rotation_order": "YZX",
   "center_point": [{"id": "y", "value": 160}],
   "rotation": [{"id": "x", "label": "Bend", "min": -30, "max": 25, "clamped": true}],
   "translation": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}],
   "scale": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}],
   "general_scale": {"id": "general_scale", "locked": true}},
  {"id": "l_eye", "type": "bone", "parent": "#head", "label": "Left Eye", "rotation_order": "ZXY",
   "center_point": [{"id": "x", "value": 3}, {"id": "y", "value": 165}, {"id": "z", "value": 8}],
   "rotation": [{"id": "x", "label": "Up-Down", "min": -30, "max": 30, "clamped": true},
                {"id": "y", "label": "Side-Side", "min": -30, "max": 40, "clamped": true}],
   "translation": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}],
   "scale": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}],
   "general_scale": {"id": "general_scale", "locked": true}},
  {"id": "l_lipcorner", "type": "bone", "parent": "#head", "rotation": [{"id": "z", "min": -10, "max": 10}],
   "translation": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}],
   "scale": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}],
   "general_scale": {"id": "general_scale", "locked": true}}]})";

Skeleton figureSkeleton() {
  auto skeleton = fv::daz::readSkeleton(*parsed(kFigure));
  EXPECT_TRUE(skeleton);
  return skeleton ? *skeleton : Skeleton{};
}

// The figure's skeleton with a skirt's bone of its own under the hip, as a worn item adds it
Skeleton withSkirt() {
  Skeleton skeleton = figureSkeleton();
  Bone     skirt{.id = "skirt", .name = "skirt", .parent = skeleton.find("hip")};
  skeleton.bones.push_back(skirt);
  return skeleton;
}

uint32_t indexOf(const PoseRig& rig, std::string_view id) {
  const PoseBone* bone = rig.find(id);
  EXPECT_NE(bone, nullptr) << id;
  return bone ? uint32_t(bone - rig.bones.data()) : 0;
}

ShapeValues posedAs(std::vector<PoseValue> pose) {
  return ShapeValues{.pose = std::move(pose)};
}

// The content folder FV_DAZ_LIBRARY names, for the tests that read a real library; none without it
std::optional<std::filesystem::path> realLibrary() {
  char*  variable = nullptr;
  size_t length   = 0;
  if(_dupenv_s(&variable, &length, "FV_DAZ_LIBRARY") != 0 || !variable)
    return std::nullopt;
  const std::u8string root(reinterpret_cast<const char8_t*>(variable));
  std::free(variable);
  return std::filesystem::path(root);
}
}  // namespace

TEST(DazPose, ABonesChannelsSayHowTheyMayBePosed) {
  const Skeleton skeleton = figureSkeleton();
  const Bone&    thigh    = skeleton.bones[*skeleton.find("l_thigh")];
  EXPECT_EQ(thigh.label, "Left Thigh");
  const fv::daz::ChannelControl& bend = thigh.controls[fv::daz::channelSlot(Motion::Rotation, 0)];
  EXPECT_EQ(bend.label, "Bend");
  EXPECT_FLOAT_EQ(bend.min, -115.0f);
  EXPECT_FLOAT_EQ(bend.max, 35.0f);
  EXPECT_TRUE(bend.clamped);
  EXPECT_TRUE(thigh.controls[fv::daz::channelSlot(Motion::Rotation, 1)].clamped);  // a 1 for true
  EXPECT_TRUE(thigh.controls[fv::daz::channelSlot(Motion::Translation, 0)].locked);
  EXPECT_FALSE(thigh.controls[fv::daz::channelSlot(Motion::Scale, fv::daz::kGeneralAxis)].visible);
  // what a definition doesn't give is free: DSON's limits, not clamped
  const Bone& root = skeleton.bones[*skeleton.find("Genesis9")];
  EXPECT_FALSE(root.controls[0].clamped);
  EXPECT_FLOAT_EQ(root.controls[0].max, fv::daz::kUnlimited);
  EXPECT_TRUE(root.controls[0].visible);
}

TEST(DazPose, BonesAreGroupedAsTheOldAppGroupedThem) {
  EXPECT_EQ(fv::daz::poseGroupOf("Genesis9", true), PoseGroup::Figure);
  for(const char* torso : {"hip", "pelvis", "spine3", "abdomenLower", "chestUpper", "l_pectoral", "lPectoral"})
    EXPECT_EQ(fv::daz::poseGroupOf(torso, false), PoseGroup::Torso) << torso;
  for(const char* head : {"head", "neck1", "neckUpper"})
    EXPECT_EQ(fv::daz::poseGroupOf(head, false), PoseGroup::HeadNeck) << head;
  for(const char* arm : {"l_shoulder", "l_upperarm", "lShldrBend", "lForearmTwist", "l_hand", "l_index2", "lCarpal1", "lCollar"})
    EXPECT_EQ(fv::daz::poseGroupOf(arm, false), PoseGroup::LeftArm) << arm;
  for(const char* leg : {"r_thigh", "rThighBend", "r_shin", "r_metatarsal", "r_indextoe1", "rSmallToe2"})
    EXPECT_EQ(fv::daz::poseGroupOf(leg, false), PoseGroup::RightLeg) << leg;
  for(const char* face : {"l_eye", "lEye", "l_eyelidupper", "lowerjaw", "upperteeth", "l_lipcorner", "CenterBrow", "tongue01"})
    EXPECT_EQ(fv::daz::poseGroupOf(face, false), PoseGroup::Face) << face;
  EXPECT_EQ(fv::daz::poseGroupOf("skirt1", false), PoseGroup::Other);
  EXPECT_EQ(fv::daz::poseGroupLabel(PoseGroup::HeadNeck), "Head & neck");

  for(const char* eye : {"lEye", "r_eye", "Left Eye", "right_eyeball"})
    EXPECT_TRUE(fv::daz::isEyeBone(eye)) << eye;
  for(const char* other : {"l_eyelidupper", "eye", "lEar"})
    EXPECT_FALSE(fv::daz::isEyeBone(other)) << other;

  const std::vector<std::string> names = {"l_thigh",    "hip",      "r_thigh",  "lShldrBend",
                                          "rShldrBend", "Left Eye", "Right Eye"};
  EXPECT_EQ(fv::daz::poseCounterparts(names), (std::vector<int>{2, -1, 0, 4, 3, 6, 5}));
}

TEST(DazPose, AFiguresOwnBonesAreListedWithWhatTheyPose) {
  const Skeleton skeleton = withSkirt();
  const auto     skirt    = uint32_t(skeleton.bones.size() - 1);
  const PoseRig  rig      = fv::daz::poseRigOf(skeleton, 0, std::vector<uint32_t>{skirt});
  // the figure's own, not the skirt's
  ASSERT_EQ(rig.bones.size(), skeleton.bones.size() - 1);
  EXPECT_EQ(rig.ofBone[skirt], -1);
  EXPECT_EQ(rig.bones[0].group, PoseGroup::Figure);
  EXPECT_EQ(rig.bones[0].label, "Genesis 9");
  EXPECT_EQ(rig.bones[0].axes.size(), 10u);  // nothing listed: everything free

  // the hip: its turns and moves, and its scales DAZ Studio hides (the old app's PoseRig posed them)
  const PoseBone& hip = rig.bones[indexOf(rig, "hip")];
  ASSERT_EQ(hip.axes.size(), 10u);
  EXPECT_EQ(hip.axes[0].label, "X Rotate");
  EXPECT_FALSE(hip.axes[0].hidden);
  EXPECT_EQ(hip.axes[3].motion, Motion::Translation);
  EXPECT_EQ(hip.axes[6].motion, Motion::Scale);
  EXPECT_TRUE(hip.axes[6].hidden);
  EXPECT_EQ(hip.axes[9].axis, fv::daz::kGeneralAxis);
  EXPECT_FLOAT_EQ(hip.axes[9].initial, 1.0f);
  // a thigh: its three turns within their limits, its hidden scales, not its locked moves; its
  // counterpart the other
  const PoseBone& thigh = rig.bones[indexOf(rig, "l_thigh")];
  ASSERT_EQ(thigh.axes.size(), 7u);
  EXPECT_FALSE(thigh.find(Motion::Translation, 0));
  EXPECT_EQ(thigh.group, PoseGroup::LeftLeg);
  EXPECT_FLOAT_EQ(thigh.find(Motion::Rotation, 0)->min, -115.0f);
  EXPECT_EQ(thigh.mirror, indexOf(rig, "r_thigh"));
  EXPECT_FALSE(rig.bones[indexOf(rig, "hip")].mirror);
  EXPECT_EQ(rig.bones[indexOf(rig, "l_thightwist1")].axes.size(), 1u);
  // the face rig, under the head
  EXPECT_TRUE(rig.bones[indexOf(rig, "l_eye")].face);
  EXPECT_TRUE(rig.bones[indexOf(rig, "l_lipcorner")].face);
  EXPECT_FALSE(rig.bones[indexOf(rig, "head")].face);

  // a click picks: a bone that poses something itself; the face rig's the head; a twist beside the
  // chain's, or the skirt's, the bone above; the figure's own nothing
  const auto pickOf = [&](std::string_view id) { return rig.pickOf[*skeleton.find(id)]; };
  EXPECT_EQ(pickOf("l_thigh"), int32_t(indexOf(rig, "l_thigh")));
  EXPECT_EQ(pickOf("l_eye"), int32_t(indexOf(rig, "head")));
  EXPECT_EQ(pickOf("l_lipcorner"), int32_t(indexOf(rig, "head")));
  EXPECT_EQ(pickOf("l_thightwist1"), int32_t(indexOf(rig, "l_thigh")));
  EXPECT_EQ(rig.pickOf[skirt], int32_t(indexOf(rig, "hip")));
  EXPECT_EQ(pickOf("Genesis9"), -1);
}

// A bone whose only channels DAZ Studio hides (Genesis' hand scales, a figure's teeth): posed, listed,
// reset and counted as any other, as the old app's PoseRig had them; but a click on it picks the bone
// above, which poses what DAZ Studio shows
TEST(DazPose, AChannelDazStudioHidesIsPosedAsAnyOther) {
  const std::string text     = R"({"node_library": [
    {"id": "Fig", "type": "figure"},
    {"id": "hip", "type": "bone", "parent": "#Fig", "rotation": [{"id": "x", "min": -90, "max": 90, "clamped": true}],
     "translation": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}],
     "scale": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}],
     "general_scale": {"id": "general_scale", "locked": true}},
    {"id": "l_hand", "type": "bone", "parent": "#hip", "label": "Left Hand",
     "rotation": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}],
     "translation": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}],
     "scale": [{"id": "x", "visible": false}, {"id": "y", "visible": false}, {"id": "z", "visible": false}],
     "general_scale": {"id": "general_scale", "locked": true}}]})";
  const auto        skeleton = fv::daz::readSkeleton(*parsed(text));
  ASSERT_TRUE(skeleton);
  const PoseRig   rig  = fv::daz::poseRigOf(*skeleton, 0, {});
  const PoseBone& hand = rig.bones[indexOf(rig, "l_hand")];
  ASSERT_EQ(hand.axes.size(), 3u);
  EXPECT_TRUE(hand.axes[0].hidden);
  EXPECT_FALSE(hand.showsAny());
  EXPECT_EQ(rig.pickOf[*skeleton->find("l_hand")], int32_t(indexOf(rig, "hip")));

  // a preset's Scale X is applied, not left out; then counted posed, and reset
  ShapeValues                  values;
  const std::vector<PoseValue> wider   = {{.bone = "l_hand", .motion = Motion::Scale, .axis = 0, .value = 1.3f}};
  const fv::daz::PoseApplied   applied = fv::daz::applyPose(values, rig, wider);
  EXPECT_EQ(applied.applied, 1u);
  EXPECT_EQ(applied.ignored, 0u);
  EXPECT_EQ(fv::daz::posedCount(values, rig), 1u);
  EXPECT_EQ(fv::daz::resetChanges(values, rig).size(), 1u);
  EXPECT_EQ(fv::daz::defaultPoseChanges(values, rig).size(), 1u);
  size_t copied = 0;
  for(const PoseValue& value : fv::daz::copiedPose(values, rig))
    copied += value.bone == "l_hand" ? 1 : 0;
  EXPECT_EQ(copied, 3u);
}

// The pose read in one pass is what each channel reads alone: by a bone's id or its name, the last
// value of a channel set twice, a bone it hasn't left out
TEST(DazPose, APoseReadInOnePassIsEachChannelsValue) {
  const PoseRig     rig    = fv::daz::poseRigOf(figureSkeleton(), 0, {});
  const ShapeValues values = posedAs({{.bone = "LeftThigh", .motion = Motion::Rotation, .axis = 0, .value = -20.0f},
                                      {.bone = "l_thigh", .motion = Motion::Rotation, .axis = 0, .value = -30.0f},
                                      {.bone = "l_thigh", .motion = Motion::Scale, .axis = 1, .value = 1.2f},
                                      {.bone = "hip", .motion = Motion::Translation, .axis = 1, .value = 4.0f},
                                      {.bone = "tail", .motion = Motion::Rotation, .axis = 0, .value = 9.0f},
                                      {.bone = "l_eye", .motion = Motion::Rotation, .axis = 0, .value = 0.0f}});
  const fv::daz::PoseReading reading(values, rig);
  size_t                     posed = 0;
  for(uint32_t b = 0; b < rig.bones.size(); ++b) {
    const PoseBone& bone = rig.bones[b];
    for(size_t a = 0; a < bone.axes.size(); ++a)
      EXPECT_FLOAT_EQ(reading.value(b, a), fv::daz::poseValueOf(values, bone, bone.axes[a])) << bone.id << " " << a;
    EXPECT_EQ(reading.posed(b), fv::daz::posed(values, bone)) << bone.id;
    posed += reading.posed(b) ? 1 : 0;
  }
  EXPECT_EQ(posed, 2u);  // the thigh and the hip; the eye at its files' value isn't
  EXPECT_EQ(reading.posedCount(), 2u);
  EXPECT_FLOAT_EQ(reading.value(indexOf(rig, "l_thigh"), 0), -30.0f);
}

TEST(DazPose, ValuesPutOnAPoseAreHeldWithinTheirLimitsAndBackAtRestAreNoLongerSet) {
  const PoseRig rig = fv::daz::poseRigOf(figureSkeleton(), 0, {});
  ShapeValues   values;
  // a bend past its limit is held at it; a twist by the bone's name; a locked move, a twist bone's, and
  // a bone it hasn't left out
  const std::vector<PoseValue> changes = {{.bone = "l_thigh", .motion = Motion::Rotation, .axis = 0, .value = -150.0f},
                                          {.bone = "l_thigh", .motion = Motion::Rotation, .axis = 1, .value = 10.0f},
                                          {.bone = "l_thigh", .motion = Motion::Translation, .axis = 0, .value = 5.0f},
                                          {.bone = "l_thightwist1", .motion = Motion::Rotation, .axis = 0, .value = 3.0f},
                                          {.bone = "tail", .motion = Motion::Rotation, .axis = 0, .value = 5.0f},
                                          {.bone = "tail", .motion = Motion::Scale, .axis = 0, .value = 1.0f}};
  const fv::daz::PoseApplied applied = fv::daz::applyPose(values, rig, changes);
  EXPECT_TRUE(applied.changed);
  EXPECT_EQ(applied.applied, 2u);
  EXPECT_EQ(applied.skipped, 1u);  // the tail's turn; its scale of 1 would pose nothing
  EXPECT_EQ(applied.ignored, 3u);
  ASSERT_EQ(values.pose.size(), 2u);
  EXPECT_EQ(values.pose[0], (PoseValue{.bone = "l_thigh", .motion = Motion::Rotation, .axis = 0, .value = -115.0f}));
  const PoseBone& thigh = *rig.find("l_thigh");
  EXPECT_FLOAT_EQ(fv::daz::poseValueOf(values, thigh, *thigh.find(Motion::Rotation, 1)), 10.0f);
  EXPECT_EQ(fv::daz::posedCount(values, rig), 1u);

  // a value by its bone's name replaced, under its id; the same again changes nothing; back at its
  // files' value no longer set
  values.pose = {{.bone = "LeftThigh", .motion = Motion::Rotation, .axis = 0, .value = 5.0f}};
  EXPECT_TRUE(fv::daz::applyPose(values, rig,
                                 std::vector<PoseValue>{{.bone = "l_thigh", .motion = Motion::Rotation, .axis = 0, .value = 6.0f}})
                  .changed);
  EXPECT_EQ(values.pose, (std::vector<PoseValue>{{.bone = "l_thigh", .motion = Motion::Rotation, .axis = 0, .value = 6.0f}}));
  EXPECT_FALSE(fv::daz::applyPose(values, rig,
                                  std::vector<PoseValue>{{.bone = "l_thigh", .motion = Motion::Rotation, .axis = 0, .value = 6.0f}})
                   .changed);
  EXPECT_TRUE(fv::daz::applyPose(values, rig,
                                 std::vector<PoseValue>{{.bone = "l_thigh", .motion = Motion::Rotation, .axis = 0, .value = 0.0f}})
                  .changed);
  EXPECT_TRUE(values.pose.empty());
}

TEST(DazPose, ThePoseIsResetStraightenedMirroredAndCopiedAsTheOldAppDidIt) {
  const PoseRig     rig    = fv::daz::poseRigOf(figureSkeleton(), 0, {});
  const ShapeValues values = posedAs({{.bone = "Genesis9", .motion = Motion::Translation, .axis = 0, .value = 50.0f},
                                      {.bone = "l_thigh", .motion = Motion::Rotation, .axis = 0, .value = -40.0f},
                                      {.bone = "l_thigh", .motion = Motion::Rotation, .axis = 2, .value = 30.0f},
                                      {.bone = "hip", .motion = Motion::Rotation, .axis = 1, .value = 20.0f}});
  // Reset: every channel back
  ShapeValues reset = values;
  fv::daz::applyPose(reset, rig, fv::daz::resetChanges(values, rig));
  EXPECT_TRUE(reset.pose.empty());
  // Default pose: straight, the figure where it stands
  ShapeValues straight = values;
  fv::daz::applyPose(straight, rig, fv::daz::defaultPoseChanges(values, rig));
  EXPECT_EQ(straight.pose,
            (std::vector<PoseValue>{{.bone = "Genesis9", .motion = Motion::Translation, .axis = 0, .value = 50.0f}}));
  // one bone back
  EXPECT_EQ(fv::daz::boneResetChanges(values, *rig.find("l_thigh")).size(), 2u);

  // Mirror: the left thigh's pose on the right one, a side-side turn the other way (held within the
  // right's limits), the hip's twist the other way, the left one straight
  ShapeValues mirrored = values;
  fv::daz::applyPose(mirrored, rig, fv::daz::mirrorChanges(values, rig));
  const auto at = [&](const ShapeValues& in, std::string_view bone, Motion motion, int axis) {
    const PoseBone& b = *rig.find(bone);
    return fv::daz::poseValueOf(in, b, *b.find(motion, axis));
  };
  EXPECT_FLOAT_EQ(at(mirrored, "r_thigh", Motion::Rotation, 0), -40.0f);
  EXPECT_FLOAT_EQ(at(mirrored, "r_thigh", Motion::Rotation, 2), -30.0f);
  EXPECT_FLOAT_EQ(at(mirrored, "l_thigh", Motion::Rotation, 0), 0.0f);
  EXPECT_FLOAT_EQ(at(mirrored, "hip", Motion::Rotation, 1), -20.0f);
  EXPECT_FLOAT_EQ(at(mirrored, "Genesis9", Motion::Translation, 0), -50.0f);
  // twice is as it was
  ShapeValues back = mirrored;
  fv::daz::applyPose(back, rig, fv::daz::mirrorChanges(mirrored, rig));
  for(const PoseBone& bone : rig.bones)
    for(const PoseAxis& axis : bone.axes)
      EXPECT_FLOAT_EQ(fv::daz::poseValueOf(back, bone, axis), fv::daz::poseValueOf(values, bone, axis)) << bone.id;

  // Symmetry: the right as the left, the left and the middle left as they are
  ShapeValues symmetric = values;
  fv::daz::applyPose(symmetric, rig, fv::daz::symmetryChanges(values, rig, true));
  EXPECT_FLOAT_EQ(at(symmetric, "r_thigh", Motion::Rotation, 2), -30.0f);
  EXPECT_FLOAT_EQ(at(symmetric, "l_thigh", Motion::Rotation, 2), 30.0f);
  EXPECT_FLOAT_EQ(at(symmetric, "hip", Motion::Rotation, 1), 20.0f);
  EXPECT_TRUE(fv::daz::symmetryChanges(values, rig, false).size() == 2u);  // the left takes the right's straight bend and side

  // Copy: every channel posed, by name, which another figure's bones of those names take
  const std::vector<PoseValue> copied = fv::daz::copiedPose(values, rig);
  size_t                       axes   = 0;
  for(const PoseBone& bone : rig.bones)
    axes += bone.axes.size();
  EXPECT_EQ(copied.size(), axes);
  ShapeValues pasted;
  fv::daz::applyPose(pasted, rig, copied);
  EXPECT_EQ(fv::daz::posedCount(pasted, rig), 3u);
}

TEST(DazPose, ABonesTurnIsItsChannelsAndBack) {
  std::mt19937                          random(7);
  std::uniform_real_distribution<float> angle(-170.0f, 170.0f), small(-80.0f, 80.0f);
  for(const char* order : {"XYZ", "XZY", "YXZ", "YZX", "ZXY", "ZYX"})
    for(int trial = 0; trial < 50; ++trial) {
      const glm::vec3 orientation(angle(random), small(random), angle(random));
      glm::vec3       rotation(angle(random), angle(random), angle(random));
      rotation[order[1] - 'X'] = small(random);  // its middle axis within a quarter turn: one form of two
      const glm::mat3 turn     = fv::daz::poseTurn(orientation, order, rotation);
      const glm::vec3 again    = fv::daz::poseRotationOf(turn, orientation, order, rotation);
      expectNear(again, rotation, 5e-3f);
      // from elsewhere, the same turn: a form whose turn is the same
      const glm::vec3 other = fv::daz::poseRotationOf(turn, orientation, order, glm::vec3(0.0f));
      const glm::mat3 same  = fv::daz::poseTurn(orientation, order, other);
      for(int c = 0; c < 3; ++c)
        expectNear(same[c], turn[c]);
      // a channel's ring turns the bone about its axis: a small change of it is a small turn about it
      for(int k = 0; k < 3; ++k) {
        glm::vec3 moved = rotation;
        moved[k] += 1.0f;
        const glm::mat3 by   = fv::daz::poseTurn(orientation, order, moved) * glm::transpose(turn);
        const glm::vec3 axis = fv::daz::poseChannelAxis(orientation, order, rotation, k);
        const glm::mat3 about(glm::rotate(glm::mat4(1.0f), glm::radians(1.0f), axis));
        for(int c = 0; c < 3; ++c)
          expectNear(by[c], about[c], 1e-4f);
      }
    }
  // a drag past a half turn keeps going the same way
  const glm::mat3 turned = fv::daz::poseTurn(glm::vec3(0.0f), "XYZ", glm::vec3(190.0f, 0.0f, 0.0f));
  expectNear(fv::daz::poseRotationOf(turned, glm::vec3(0.0f), "XYZ", glm::vec3(170.0f, 0.0f, 0.0f)), glm::vec3(190.0f, 0.0f, 0.0f));
}

TEST(DazPose, AnEyeIsTurnedToLookAtAPoint) {
  // a bone at the origin facing +Z, its parent turned a quarter about Y (facing +X in the world)
  const glm::mat3 parent(glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(0, 1, 0)));
  const glm::vec3 orientation(10.0f, 0.0f, 0.0f);
  const glm::vec3 target(1.0f, 1.0f, 0.0f);
  const auto      turn = fv::daz::aimRotation(orientation, "ZXY", parent, glm::vec3(0.0f), target, glm::vec3(0.0f));
  ASSERT_TRUE(turn);
  const glm::vec3 gaze = parent * fv::daz::poseTurn(orientation, "ZXY", *turn) * glm::vec3(0, 0, 1);
  expectNear(gaze, glm::normalize(target));
  EXPECT_FALSE(fv::daz::aimRotation(orientation, "ZXY", parent, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f)));
}

TEST(DazPose, AClickPicksTheBoneWhoseSkinIsStrongestWhereItLands) {
  const Skeleton skeleton = withSkirt();
  const auto     skirt    = uint32_t(skeleton.bones.size() - 1);
  const PoseRig  rig      = fv::daz::poseRigOf(skeleton, 0, std::vector<uint32_t>{skirt});
  // a model of the skeleton (node n + 1 its bone n), one vertex set skinned to it: a point on the left
  // thigh, one on the eye, one on the skirt, and one held by the figure's own bone alone
  fv::scene::Model model;
  model.nodes.push_back({.name = "figure"});
  for(const Bone& bone : skeleton.bones)
    model.nodes.push_back({.name = bone.id, .parent = bone.parent ? *bone.parent + 1 : 0, .local = glm::mat4(1.0f)});
  fv::scene::Skin skin;
  for(uint32_t b = 0; b < skeleton.bones.size(); ++b) {
    skin.joints.push_back(b + 1);
    skin.inverseBinds.push_back(glm::mat4(1.0f));
  }
  model.skins.push_back(skin);
  const auto               joint = [&](std::string_view id) { return uint16_t(*skeleton.find(id)); };
  fv::scene::ModelVertices set;
  set.vertices.positions = {{0.1f, 0.6f, 0.0f}, {0.03f, 1.65f, 0.08f}, {0.0f, 0.8f, 0.15f}, {0.0f, 2.0f, 0.0f}};
  set.skin               = 0;
  set.influences         = std::vector<fv::scene::Influences>{
      {.joints = {{joint("hip"), joint("l_thigh"), 0, 0}, {joint("l_eye"), 0, 0, 0}, {joint("skirt"), 0, 0, 0}, {joint("Genesis9"), 0, 0, 0}},
       .weights = {{0.2f, 0.8f, 0, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}, {1, 0, 0, 0}}}};
  model.vertices.push_back(set);
  const fv::scene::NodePose rest;
  EXPECT_EQ(fv::daz::pickBone(rig, model, rest, {0.11f, 0.62f, 0.01f}), indexOf(rig, "l_thigh"));
  EXPECT_EQ(fv::daz::pickBone(rig, model, rest, {0.03f, 1.66f, 0.09f}), indexOf(rig, "head"));
  EXPECT_EQ(fv::daz::pickBone(rig, model, rest, {0.0f, 0.8f, 0.16f}), indexOf(rig, "hip"));
  // nearest the figure's own: the next nearest that picks something
  EXPECT_EQ(fv::daz::pickBone(rig, model, rest, {0.0f, 1.95f, 0.0f}), indexOf(rig, "head"));

  // posed: the thigh's vertex where the thigh's turn put it, a metre aside
  fv::scene::NodePose posed = fv::daz::nodeWorlds(model, {}, glm::mat4(1.0f));  // each node's own (all identity)
  posed[*skeleton.find("l_thigh") + 1] = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 0.0f, 0.0f));
  EXPECT_EQ(fv::daz::pickBone(rig, model, posed, {1.1f, 0.6f, 0.0f}), indexOf(rig, "l_thigh"));
  EXPECT_NE(fv::daz::pickBone(rig, model, posed, {0.1f, 0.6f, 0.0f}), indexOf(rig, "l_thigh"));
}

// With FV_DAZ_LIBRARY naming a content folder: Genesis 9's bones as the Pose tab lists them, and how
// long a click's pick of a bone takes on Leyla 9 as her sample scene has her (her clothes, her hair)
TEST(DazPose, Genesis9sBonesAreListedAndPickedFast) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  const fv::io::SceneFile scene =
      fv::io::readSceneFile(std::filesystem::path(__FILE__).parent_path() / "../../../samples/Leyla 9.fvscene");
  ASSERT_TRUE(scene.ok()) << scene.error;
  ASSERT_FALSE(scene.props.empty());
  const fv::io::SceneProp& prop = scene.props.front();
  fv::daz::AssetRequest request{.asset = prop.asset, .morphs = prop.morphs, .choices = prop.choices, .edits = prop.materials};
  for(const auto& worn : prop.worn)
    request.worn.push_back(
        {.asset = worn.asset, .color = worn.color.value_or(""), .key = worn.key, .label = worn.label, .id = worn.id});
  fv::daz::AssetStore store(fv::daz::Library({*root}));
  const auto          loaded = fv::daz::loadAsset(store, request);  // not subdivided: a pick reads the cages
  ASSERT_TRUE(loaded) << loaded.error();
  ASSERT_TRUE(loaded->figure);
  const PoseRig& rig  = loaded->figure->poseRig();
  size_t         axes = 0, face = 0, mirrored = 0;
  for(const PoseBone& bone : rig.bones) {
    axes += bone.axes.size();
    face += bone.face ? 1 : 0;
    mirrored += bone.mirror ? 1 : 0;
  }
  std::printf("Genesis 9: %zu bones listed, %zu channels to pose, %zu of the face rig, %zu with a counterpart\n",
              rig.bones.size(), axes, face, mirrored);
  const PoseBone* arm = rig.find("l_upperarm");
  ASSERT_NE(arm, nullptr);
  EXPECT_EQ(arm->group, PoseGroup::LeftArm);
  EXPECT_EQ(arm->label, "Left Upper Arm");
  ASSERT_EQ(arm->axes.size(), 7u);  // its three turns and its scales, Scale X, Y and Z hidden by DAZ Studio
  EXPECT_TRUE(arm->find(Motion::Scale, 0)->hidden);
  EXPECT_FALSE(arm->find(Motion::Scale, fv::daz::kGeneralAxis)->hidden);
  EXPECT_EQ(arm->axes[0].label, "Twist");
  EXPECT_FLOAT_EQ(arm->axes[0].min, -95.0f);
  ASSERT_TRUE(arm->mirror);
  EXPECT_EQ(rig.bones[*arm->mirror].id, "r_upperarm");
  EXPECT_EQ(rig.find("Genesis9")->group, PoseGroup::Figure);
  EXPECT_EQ(rig.find("l_eye")->group, PoseGroup::Face);

  // a click on the left hand's back picks a bone of the left arm
  const auto&                  model = loaded->model;
  const std::vector<glm::mat4> world = fv::daz::nodeWorlds(model, loaded->pose, glm::mat4(1.0f));
  const glm::vec3              hand  = glm::vec3(world[rig.find("l_hand")->bone + 1][3]);
  const auto                   start = std::chrono::steady_clock::now();
  const auto                   bone = fv::daz::pickBone(rig, model, loaded->pose, hand + glm::vec3(0.03f, 0.02f, 0.0f));
  const double ms     = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  size_t       points = 0;
  for(const auto& set : model.vertices)
    points += set.vertices.positions.size();
  ASSERT_TRUE(bone);
  std::printf("  a click by the left hand picks %s, over %zu points in %.2f ms\n", rig.bones[*bone].label.c_str(), points, ms);
  EXPECT_EQ(rig.bones[*bone].group, PoseGroup::LeftArm);

  // a full-body pose (every turn set, as a pose preset sets them) read whole, as the Pose tab reads it
  // at each edit: in one pass, against channel by channel
  ShapeValues full;
  for(const PoseBone& posedBone : rig.bones)
    for(const PoseAxis& axis : posedBone.axes)
      if(axis.motion == Motion::Rotation)
        full.pose.push_back(
            {.bone = posedBone.id, .motion = axis.motion, .axis = axis.axis, .value = axis.held(axis.initial + 5.0f)});
  const auto                 readFrom = std::chrono::steady_clock::now();
  const fv::daz::PoseReading reading(full, rig);
  const double readMs  = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - readFrom).count();
  const auto   oneFrom = std::chrono::steady_clock::now();
  size_t       same    = 0;
  for(uint32_t b = 0; b < rig.bones.size(); ++b)
    for(size_t a = 0; a < rig.bones[b].axes.size(); ++a)
      same += fv::daz::poseValueOf(full, rig.bones[b], rig.bones[b].axes[a]) == reading.value(b, a) ? 1 : 0;
  const double oneMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - oneFrom).count();
  EXPECT_EQ(same, axes);
  std::printf("  a pose of %zu values read in one pass in %.3f ms (%zu bones posed); channel by channel, %.3f ms\n",
              full.pose.size(), readMs, reading.posedCount(), oneMs);

  // her upper arm bent as a drag of the gizmo bends it, ten steps: what each costs her reshape (her
  // joint correctives, what she wears fitted to them, her pose)
  std::shared_ptr<const fv::daz::Shape> made   = loaded->shape;
  fv::scene::Model                      model2 = loaded->model;
  std::vector<double>                   steps;
  for(int step = 1; step <= 10; ++step) {
    ShapeValues values = made->values;
    fv::daz::applyPose(values, rig,
                       std::vector<PoseValue>{
                           {.bone = "l_upperarm", .motion = Motion::Rotation, .axis = 2, .value = 6.0f * float(step)}});
    const auto at       = std::chrono::steady_clock::now();
    auto       reshaped = loaded->figure->reshape(store, values, model2, made.get());
    steps.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - at).count());
    model2 = std::move(reshaped.model);
    made   = std::move(reshaped.shape);
  }
  EXPECT_FLOAT_EQ(made->bones[rig.find("l_upperarm")->bone].channels.rotation.z, 60.0f);
  std::vector<double> later(steps.begin() + 1, steps.end());
  std::ranges::sort(later);
  std::printf("  her upper arm bent: first step %.1f ms, then %.1f ms median, %.1f ms the most\n", steps.front(),
              later[later.size() / 2], later.back());
  EXPECT_LT(later[later.size() / 2], 100.0);
}
