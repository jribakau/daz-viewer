#include "engine/daz/rig.hpp"

#include <gtest/gtest.h>

using fv::daz::Bone;
using fv::daz::BoneChannels;
using fv::daz::DsonFile;
using fv::daz::Motion;
using fv::daz::readSkeleton;
using fv::daz::readSkin;
using fv::daz::Skeleton;

namespace {
std::shared_ptr<const DsonFile> parsed(const std::string& text) {
  auto file = DsonFile::parse({reinterpret_cast<const std::byte*>(text.data()), text.size()}, "data/figure.dsf");
  EXPECT_TRUE(file) << file.error();
  return *file;
}

void expectNear(const glm::vec3& a, const glm::vec3& b) {
  EXPECT_NEAR(glm::distance(a, b), 0.0f, 1e-5f) << a.x << " " << a.y << " " << a.z << " vs " << b.x << " " << b.y << " " << b.z;
}

// A figure, its arm (listed before the shoulder it hangs from) and the shoulder, and the arm's twist
const std::string kFigure = R"({"node_library": [
  {"id": "Figure", "type": "figure", "general_scale": {"value": 1}},
  {"id": "arm", "name": "Arm", "type": "bone", "parent": "#shoulder", "rotation_order": "YZX", "inherits_scale": false,
   "center_point": [{"id": "x", "value": 20}, {"id": "y", "value": 150}, {"id": "z", "value": 0}],
   "orientation": [{"id": "z", "value": -45}],
   "rotation": [{"id": "x", "value": 0}, {"id": "y", "value": 0, "current_value": 5}, {"id": "z", "value": 0}]},
  {"id": "shoulder", "type": "bone", "parent": "#Figure", "center_point": [{"id": "x", "value": 10}, {"id": "y", "value": 150}]},
  {"id": "twist", "type": "bone", "parent": "#arm", "rotation_order": "XYZ",
   "formulas": [
     {"output": "twist:#twist?rotation/x", "operations": [{"op": "push", "url": "arm:#arm?rotation/x"}, {"op": "push", "val": -0.75}, {"op": "mult"}]},
     {"output": "twist:#twist?rotation/y", "operations": [{"op": "push", "url": "arm:#arm?rotation/y"},
       {"op": "push", "val": [0, 0, 0, 0, 0]}, {"op": "push", "val": [90, 1, 0, 0, 0]}, {"op": "push", "val": 2}, {"op": "spline_linear"}]},
     {"output": "Bend:/data/morph.dsf#Bend?value", "operations": [{"op": "push", "val": 1}]},
     {"output": "twist:#twist?end_point/x", "operations": [{"op": "push", "val": 1}]},
     {"output": "twist:#twist?rotation/z", "operations": [{"op": "push", "val": 1}, {"op": "spline_bezier"}]}]},
  {"id": "Lid", "type": "node"}]})";
}  // namespace

TEST(DazRig, ASkeletonIsItsBonesParentsFirstWithTheirFormulas) {
  const auto file     = parsed(kFigure);
  const auto skeleton = readSkeleton(*file);
  ASSERT_TRUE(skeleton);
  ASSERT_EQ(skeleton->bones.size(), 4u);  // the node that isn't a bone left out
  EXPECT_EQ(skeleton->bones[0].id, "Figure");
  EXPECT_EQ(skeleton->bones[1].id, "shoulder");  // before the arm that hangs from it
  const Bone& arm = skeleton->bones[*skeleton->find("Arm")];
  EXPECT_EQ(arm.id, "arm");
  EXPECT_EQ(arm.parent, skeleton->find("shoulder"));
  EXPECT_EQ(arm.center, glm::vec3(20, 150, 0));
  EXPECT_EQ(arm.orientation, glm::vec3(0, 0, -45));
  EXPECT_EQ(arm.rotationOrder, "YZX");
  EXPECT_FALSE(arm.inheritsScale);
  EXPECT_FLOAT_EQ(arm.channels.rotation.y, 5.0f);  // its current value
  // the twist's share of the arm's turn, its spline, and a morph's value; its end point left out
  ASSERT_EQ(skeleton->formulas.size(), 3u);
  EXPECT_EQ(skeleton->unread, 1u);  // an op not read
  std::vector<BoneChannels> channels(skeleton->bones.size());
  channels[*skeleton->find("arm")].rotation.x = 40.0f;
  channels[*skeleton->find("arm")].rotation.y = 45.0f;
  fv::daz::ChannelValues values;
  for(const fv::daz::Formula& formula : skeleton->formulas)
    values.add(formula);
  fv::daz::giveOwn(*skeleton, channels, values);
  const auto driven = fv::daz::drivenChannels(*skeleton, values);
  EXPECT_FLOAT_EQ(driven[*skeleton->find("twist")].rotation.x, -30.0f);
  EXPECT_NEAR(driven[*skeleton->find("twist")].rotation.y, 0.5f, 1e-5f);  // halfway along the spline's two knots
  EXPECT_FLOAT_EQ(values.value(fv::daz::channelKey("Bend", "value")), 1.0f);
  // the arm's own, not driven
  EXPECT_FLOAT_EQ(driven[*skeleton->find("arm")].rotation.x, 40.0f);
}

TEST(DazRig, ABoneTurnsAboutItsOwnAxesItsFirstAxisInnermost) {
  Bone bone{.rotationOrder = "YZX"};
  // Y first (innermost), then Z: +Z goes to +X, then to +Y
  expectNear(fv::daz::boneTurn(bone, glm::vec3(0, 90, 90)) * glm::vec3(0, 0, 1), glm::vec3(0, 1, 0));
  // its axes turned a quarter about Z: its X is the world's Y, so a turn about it is about Y
  bone = {.orientation = glm::vec3(0, 0, 90), .rotationOrder = "XYZ"};
  expectNear(fv::daz::boneTurn(bone, glm::vec3(90, 0, 0)) * glm::vec3(0, 0, 1), glm::vec3(1, 0, 0));
}

TEST(DazRig, ABoneStandsAtItsJointTurnsAboutItAndDividesOutWhatItDoesntInherit) {
  Skeleton skeleton;
  skeleton.bones = {{.id = "Figure"},
                    {.id = "arm", .parent = 0, .center = glm::vec3(0, 100, 0), .inheritsScale = false},
                    {.id = "hand", .parent = 1, .center = glm::vec3(50, 100, 0)}};
  std::vector<BoneChannels> channels(3);
  channels[0].generalScale = 2.0f;
  channels[1].rotation.z   = 90.0f;
  const auto locals        = fv::daz::boneLocals(skeleton, channels, 0.01f);
  const auto arm = locals[0] * locals[1], hand = arm * locals[2];
  // the figure's scale moves the arm's joint, but doesn't size it
  expectNear(glm::vec3(arm[3]), glm::vec3(0, 2, 0));
  EXPECT_NEAR(glm::length(glm::vec3(arm[0])), 1.0f, 1e-5f);
  // the hand, half a metre out along +X, turned with the arm to +Y
  expectNear(glm::vec3(hand[3]), glm::vec3(0, 2.5f, 0));
}

TEST(DazRig, ASkinIsEachVertexsWeightsAddingUpToOne) {
  const auto file = parsed(R"({"modifier_library": [
    {"id": "Other", "skin": {"geometry": "#other", "joints": [{"id": "hip", "node": "#hip", "node_weights": {"values": [[0, 1]]}}]}},
    {"id": "SkinBinding", "skin": {"geometry": "/data/figure.dsf#body", "joints": [
      {"id": "hip", "node": "#hip", "node_weights": {"count": 3, "values": [[0, 1], [1, 0.5], [9, 1]]}},
      {"id": "thigh", "node": "#l%20thigh", "node_weights": {"count": 1, "values": [[1, 1.5]]}},
      {"id": "old", "node": "#old", "local_weights": {"x": {"values": [[2, 0.25]]}, "y": {"values": [[2, 0.5]]}}}]},
     "extra": [{"type": "skin_settings", "general_map_mode": "DualQuat", "blend_mode": "BlendLinearDualQuat",
                "blend_weights": {"values": [[0, 1], [2, 0.25]]}}]}]})");
  const auto skin = readSkin(*file, "body", 3);
  ASSERT_TRUE(skin);
  EXPECT_EQ(skin->joints, (std::vector<std::string>{"hip", "l thigh", "old"}));
  ASSERT_EQ(skin->ofVertex.size(), 3u);
  ASSERT_EQ(skin->ofVertex[1].size(), 2u);
  EXPECT_FLOAT_EQ(skin->ofVertex[1][0].second, 0.25f);  // 0.5 of 2
  EXPECT_FLOAT_EQ(skin->ofVertex[1][1].second, 0.75f);
  // Genesis 2's TriAx: its strongest axis
  ASSERT_EQ(skin->ofVertex[2].size(), 1u);
  EXPECT_EQ(skin->ofVertex[2][0].first, 2u);
  // its share of dual quaternion skinning, the map's: none where the map has no weight
  EXPECT_EQ(skin->dualQuaternion, (std::vector<float>{1.0f, 0.0f, 0.25f}));
  EXPECT_FALSE(readSkin(*file, "missing", 3));
}
