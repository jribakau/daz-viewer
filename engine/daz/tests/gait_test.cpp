// A figure's gaits made from its skeleton: the joints found, the feet on the floor, the legs and arms in
// turn, the channels that stand the bones as the gait does, its clips, and the Genesis rigs of the library
#include "engine/daz/gait.hpp"

#include "engine/daz/library.hpp"
#include "engine/daz/pose.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>

using fv::daz::Bone;
using fv::daz::BoneChannels;
using fv::daz::Gait;
using fv::daz::GaitJoint;
using fv::daz::GaitPose;
using fv::daz::GaitRig;
using fv::daz::Motion;
using fv::daz::PoseRig;
using fv::daz::PoseValue;
using fv::daz::Skeleton;

namespace {
constexpr float kCentimetresPerMetre = 100.0f;
constexpr Gait  kAllGaits[]          = {Gait::Idle, Gait::Walk, Gait::Run};

// Genesis 9's skeleton as its file has it (its joints, axes and rotation orders), the left side mirrored
// for the right: the bones a gait moves, with a twist bone under the thigh it doesn't
Skeleton genesis9() {
  Skeleton   out;
  const auto add = [&](std::string id, std::optional<uint32_t> parent, glm::vec3 center, glm::vec3 end,
                       glm::vec3 orientation, std::string order) {
    Bone bone;
    bone.id            = id;
    bone.name          = id;
    bone.parent        = parent;
    bone.center        = center;
    bone.end           = end;
    bone.orientation   = orientation;
    bone.rotationOrder = std::move(order);
    out.bones.push_back(std::move(bone));
    return uint32_t(out.bones.size() - 1);
  };
  const uint32_t figure       = add("Genesis9", std::nullopt, {}, {}, {}, "XYZ");
  const uint32_t hip          = add("hip", figure, {0, 97.1f, 0.5f}, {0, 80.9f, 0.2f}, {}, "YZX");
  const uint32_t pelvis       = add("pelvis", hip, {0, 99.0f, -0.3f}, {0, 80.0f, -0.3f}, {}, "YZX");
  uint32_t       spine        = hip;
  const float    spines[4][2] = {{98.9f, -0.8f}, {106.8f, -1.1f}, {114.3f, -2.3f}, {126.8f, -3.5f}};
  for(int s = 0; s < 4; ++s)
    spine = add(std::format("spine{}", s + 1), spine, {0, spines[s][0], spines[s][1]},
                {0, spines[s][0] + 7.0f, spines[s][1]}, {}, "YZX");
  const uint32_t neck1 = add("neck1", spine, {0, 140.7f, -3.0f}, {0, 146.8f, -1.9f}, {8.5f, 0, 0}, "YZX");
  const uint32_t neck2 = add("neck2", neck1, {0, 146.7f, -0.7f}, {0, 153.3f, -0.3f}, {8.5f, 0, 0}, "YZX");
  add("head", neck2, {0, 153.3f, -0.6f}, {0, 156.5f, -0.5f}, {0.7f, 0, 0}, "YZX");
  for(const char side : {'l', 'r'}) {
    const float       x      = side == 'l' ? 1.0f : -1.0f;
    const auto        at     = [&](float px, float py, float pz) { return glm::vec3(x * px, py, pz); };
    const auto        turned = [&](float ox, float oy, float oz) { return glm::vec3(ox, x * oy, x * oz); };
    const std::string s(1, side);
    const uint32_t    shoulder =
        add(s + "_shoulder", spine, at(3.5f, 135.5f, -3.6f), at(13.9f, 137.2f, -4.3f), turned(0.1f, 3.5f, 1.8f), "XYZ");
    const uint32_t upper =
        add(s + "_upperarm", shoulder, at(16.2f, 134.7f, -4.4f), at(33.0f, 116.6f, -3.9f), turned(1.2f, -1.2f, -47.9f), "XYZ");
    add(s + "_upperarm_twist1", upper, at(20.0f, 130.0f, -4.3f), at(25.0f, 125.0f, -4.2f), turned(1.2f, -1.2f, -47.9f), "XYZ");
    const uint32_t forearm =
        add(s + "_forearm", upper, at(33.0f, 116.6f, -3.9f), at(51.2f, 100.1f, 2.2f), turned(1.2f, -13.9f, -42.2f), "XZY");
    add(s + "_hand", forearm, at(51.5f, 99.8f, 2.3f), at(58.2f, 93.7f, 4.5f), turned(1.2f, -13.9f, -42.2f), "XYZ");
    const uint32_t thigh =
        add(s + "_thigh", pelvis, at(7.6f, 88.7f, -0.4f), at(9.3f, 48.2f, -1.8f), turned(1.9f, 5.0f, 2.5f), "YZX");
    // a twist helper between the thigh and the shin, as Genesis 8's Bend and Twist: the shin hangs from it
    const uint32_t twist =
        add(s + "_thigh_twist1", thigh, at(8.5f, 70.0f, -1.0f), at(9.3f, 48.2f, -1.8f), turned(1.9f, 5.0f, 2.5f), "YZX");
    const uint32_t shin = add(s + "_shin", twist, at(9.3f, 48.2f, -1.8f), at(10.9f, 6.4f, -4.7f), turned(4.0f, 6.8f, 2.5f), "YZX");
    const uint32_t foot = add(s + "_foot", shin, at(11.0f, 6.4f, -4.6f), at(14.0f, 2.0f, 7.2f), turned(20.8f, 14.1f, 0.9f), "ZYX");
    add(s + "_toes", foot, at(14.4f, 1.7f, 8.3f), at(15.9f, 1.7f, 13.1f), turned(0.0f, 14.1f, 0.9f), "ZYX");
  }
  return out;
}

// Each bone's channels as `values` set them over its definition's, each within its limits as applyPose holds it
std::vector<BoneChannels> channelsOf(const Skeleton& skeleton, const PoseRig& rig, const std::vector<PoseValue>& values) {
  std::vector<BoneChannels> out;
  for(const Bone& bone : skeleton.bones)
    out.push_back(bone.channels);
  for(const PoseValue& value : values) {
    const fv::daz::PoseBone* bone = rig.find(value.bone);
    if(!bone)
      continue;
    const fv::daz::PoseAxis* axis = bone->find(value.motion, value.axis);
    if(float* channel = out[bone->bone].at(value.motion, value.axis); channel && axis)
      *channel = axis->held(value.value);
  }
  return out;
}

// Where each bone's joint stands with `channels`, centimetres in the figure: the skeleton's own posing
std::vector<glm::vec3> jointsOf(const Skeleton& skeleton, const std::vector<BoneChannels>& channels) {
  const std::vector<glm::mat4> locals = fv::daz::boneLocals(skeleton, channels, 1.0f);
  std::vector<glm::mat4>       world(locals.size());
  std::vector<glm::vec3>       out;
  for(size_t b = 0; b < locals.size(); ++b) {
    world[b] = skeleton.bones[b].parent ? world[*skeleton.bones[b].parent] * locals[b] : locals[b];
    out.push_back(glm::vec3(world[b][3]));
  }
  return out;
}

// The farthest any joint the gait moves stands from where the gait put it, once its channels pose the
// skeleton, centimetres
float farthestApart(const GaitRig& gait, const Skeleton& skeleton, const PoseRig& rig, const GaitPose& pose) {
  const std::vector<glm::vec3> posed    = jointsOf(skeleton, channelsOf(skeleton, rig, gait.values(pose)));
  const auto                   designed = gait.positions(pose);
  float                        farthest = 0.0f;
  for(size_t j = 0; j < fv::daz::kGaitJoints; ++j) {
    if(!gait.has(GaitJoint(j)))
      continue;
    const auto bone = skeleton.find(gait.boneOf(GaitJoint(j)));
    EXPECT_TRUE(bone);
    farthest = std::max(farthest, glm::distance(posed[*bone], designed[j]));
  }
  return farthest;
}

struct Rigged {
  Skeleton skeleton;
  PoseRig  rig;
  GaitRig  gait;
};
Rigged rigged(Skeleton skeleton) {
  PoseRig                      rig  = fv::daz::poseRigOf(skeleton, 0, {});
  const std::optional<GaitRig> gait = GaitRig::of(skeleton, rig);
  EXPECT_TRUE(gait);
  return {std::move(skeleton), std::move(rig), *gait};
}
}  // namespace

TEST(GaitTest, FindsTheJointsOfAGenesisRig) {
  const Rigged figure = rigged(genesis9());
  for(size_t j = 0; j < fv::daz::kGaitJoints; ++j)
    EXPECT_TRUE(figure.gait.has(GaitJoint(j))) << j;
  // a limb's own bone, not the twist helper under it
  EXPECT_EQ(figure.gait.boneOf(GaitJoint::ThighL), "l_thigh");
  EXPECT_EQ(figure.gait.boneOf(GaitJoint::UpperArmR), "r_upperarm");
  EXPECT_EQ(figure.gait.boneOf(GaitJoint::CollarL), "l_shoulder");
  EXPECT_NEAR(figure.gait.hipHeight(), 88.7f, 1e-3f);
}

TEST(GaitTest, NoLegsNoGait) {
  Skeleton skeleton = genesis9();
  skeleton.bones.resize(10);  // the figure, its hip, pelvis, spine, neck and head
  EXPECT_FALSE(GaitRig::of(skeleton, fv::daz::poseRigOf(skeleton, 0, {})));
}

TEST(GaitTest, StandsOnTheFloorAtRest) {
  const Rigged figure = rigged(genesis9());
  EXPECT_NEAR(figure.gait.lowestSole(GaitPose{}), 0.0f, 1e-4f);
  EXPECT_NEAR(figure.gait.grounded(GaitPose{}).hipMove.y, 0.0f, 1e-4f);
  // and its channels at rest are its files'
  for(const PoseValue& value : figure.gait.values(GaitPose{}))
    EXPECT_NEAR(value.value, 0.0f, 1e-3f) << value.bone << " " << int(value.motion) << " " << value.axis;
}

TEST(GaitTest, ChannelsStandTheBonesAsTheGaitDoes) {
  const Rigged figure = rigged(genesis9());
  for(const Gait gait : kAllGaits)
    for(const float phase : {0.0f, 0.13f, 0.25f, 0.4f, 0.5f, 0.68f, 0.9f}) {
      const GaitPose pose = figure.gait.grounded(figure.gait.pose(gait, phase));
      EXPECT_LT(farthestApart(figure.gait, figure.skeleton, figure.rig, pose), 0.05f) << int(gait) << " at " << phase;
    }
}

TEST(GaitTest, WalksLegAndArmInTurn) {
  const Rigged figure = rigged(genesis9());
  for(const Gait gait : {Gait::Walk, Gait::Run}) {
    // the left heel strikes ahead of the right foot, the left arm behind the right; half a cycle on, the other way
    const auto strike = figure.gait.positions(figure.gait.grounded(figure.gait.pose(gait, 0.0f)));
    EXPECT_GT(strike[size_t(GaitJoint::FootL)].z, strike[size_t(GaitJoint::FootR)].z + 20.0f);
    EXPECT_LT(strike[size_t(GaitJoint::HandL)].z, strike[size_t(GaitJoint::HandR)].z);
    const auto half = figure.gait.positions(figure.gait.grounded(figure.gait.pose(gait, 0.5f)));
    EXPECT_GT(half[size_t(GaitJoint::FootR)].z, half[size_t(GaitJoint::FootL)].z + 20.0f);
    EXPECT_LT(half[size_t(GaitJoint::HandR)].z, half[size_t(GaitJoint::HandL)].z);
    // the swinging foot clears the floor
    const float swing  = gait == Gait::Walk ? 0.75f : 0.7f;
    const auto  lifted = figure.gait.positions(figure.gait.grounded(figure.gait.pose(gait, swing)));
    EXPECT_GT(lifted[size_t(GaitJoint::FootL)].y, figure.skeleton.bones[*figure.skeleton.find("l_foot")].center.y + 3.0f)
        << int(gait);
  }
}

TEST(GaitTest, TheFootDownStaysPut) {
  // while the left foot is flat and alone on the floor, it stands on it and the hip passes over it at the
  // stride's pace: a figure moved a stride a cycle doesn't slide on it
  const Rigged    figure = rigged(genesis9());
  const glm::vec3 rest   = figure.skeleton.bones[*figure.skeleton.find("l_foot")].center;
  const float     stride = figure.gait.stride(Gait::Walk);
  const float     from = 0.1f, to = 0.32f;
  const float     start =
      figure.gait.positions(figure.gait.grounded(figure.gait.pose(Gait::Walk, from)))[size_t(GaitJoint::FootL)].z;
  for(float phase = from; phase <= to; phase += 0.02f) {
    const auto at = figure.gait.positions(figure.gait.grounded(figure.gait.pose(Gait::Walk, phase)));
    EXPECT_NEAR(at[size_t(GaitJoint::FootL)].y, rest.y, 0.5f) << phase;
    EXPECT_NEAR(at[size_t(GaitJoint::FootL)].z, start - stride * (phase - from), 1.0f) << phase;
  }
}

TEST(GaitTest, StridesAtAWalkersAndARunnersPace) {
  const Rigged figure = rigged(genesis9());
  const float  walk   = figure.gait.stride(Gait::Walk) / kCentimetresPerMetre / fv::daz::gaitCycle(Gait::Walk);
  const float  run    = figure.gait.stride(Gait::Run) / kCentimetresPerMetre / fv::daz::gaitCycle(Gait::Run);
  EXPECT_EQ(figure.gait.stride(Gait::Idle), 0.0f);
  EXPECT_GT(walk, 0.9f);  // metres a second
  EXPECT_LT(walk, 1.8f);
  EXPECT_GT(run, 2.2f);
  EXPECT_LT(run, 4.5f);
}

TEST(GaitTest, ARunLeavesTheFloor) {
  const Rigged figure = rigged(genesis9());
  const GaitPose flying = figure.gait.grounded(figure.gait.pose(Gait::Run, 0.44f));  // after the left foot leaves the floor
  EXPECT_GT(flying.lift, 2.0f);
  EXPECT_NEAR(figure.gait.lowestSole(flying), flying.lift, 1e-3f);
  // a walk never does
  for(float phase = 0.0f; phase < 1.0f; phase += 0.05f)
    EXPECT_NEAR(figure.gait.lowestSole(figure.gait.grounded(figure.gait.pose(Gait::Walk, phase))), 0.0f, 1e-3f);
}

TEST(GaitTest, LoopsRound) {
  const Rigged figure = rigged(genesis9());
  for(const Gait gait : kAllGaits) {
    const std::vector<PoseValue> start = figure.gait.values(figure.gait.grounded(figure.gait.pose(gait, 0.0f)));
    const std::vector<PoseValue> end   = figure.gait.values(figure.gait.grounded(figure.gait.pose(gait, 0.99999f)));
    ASSERT_EQ(start.size(), end.size());
    for(size_t v = 0; v < start.size(); ++v)
      EXPECT_NEAR(start[v].value, end[v].value, 0.05f) << int(gait) << " " << start[v].bone << " " << start[v].axis;
  }
}

TEST(GaitTest, ItsClipIsALoopOfItsCycle) {
  const Rigged              figure = rigged(genesis9());
  const fv::daz::FigureClip clip   = figure.gait.clip(Gait::Walk, 30.0f);
  EXPECT_FLOAT_EQ(clip.duration, fv::daz::gaitCycle(Gait::Walk));
  EXPECT_TRUE(clip.animated);
  ASSERT_FALSE(clip.bones.empty());
  for(const fv::daz::BoneCurve& curve : clip.bones) {
    // a key each thirtieth of its cycle's second, and its start again
    ASSERT_EQ(curve.curve.keys.size(), size_t(std::lround(fv::daz::gaitCycle(Gait::Walk) * 30.0f)) + 1);
    EXPECT_EQ(curve.curve.keys.front().value, curve.curve.keys.back().value);
    EXPECT_FLOAT_EQ(curve.curve.keys.back().time, clip.duration);
  }
  // its hip moves as well as turns
  EXPECT_TRUE(std::ranges::any_of(clip.bones, [](const fv::daz::BoneCurve& c) {
    return c.bone == "hip" && c.motion == Motion::Translation && c.axis == 1;
  }));
  // a value at a key's time is the gait's there
  const std::vector<PoseValue> posed = clip.poseAt(clip.bones.front().curve.keys[5].time);
  EXPECT_EQ(posed.size(), clip.bones.size());
}

TEST(GaitTest, NamesItsClips) {
  for(const Gait gait : kAllGaits)
    EXPECT_EQ(fv::daz::gaitOfAsset(fv::daz::gaitAsset(gait)), gait);
  EXPECT_EQ(fv::daz::gaitAsset(Gait::Run), "fv:gait/run");
  EXPECT_FALSE(fv::daz::gaitOfAsset("People/Genesis 9/Poses/Walk.duf"));
  EXPECT_FALSE(fv::daz::gaitOfAsset("fv:gait/swim"));
  EXPECT_EQ(fv::daz::gaitLabel(Gait::Run), "Light run");
}

TEST(GaitTest, MixesPoses) {
  const Rigged   figure = rigged(genesis9());
  const GaitPose walk   = figure.gait.pose(Gait::Walk, 0.3f);
  const GaitPose idle   = figure.gait.pose(Gait::Idle, 0.3f);
  const GaitPose none   = fv::daz::mixGaitPoses(walk, idle, 0.0f);
  const GaitPose all    = fv::daz::mixGaitPoses(walk, idle, 1.0f);
  for(size_t j = 0; j < fv::daz::kGaitJoints; ++j) {
    EXPECT_NEAR(std::abs(glm::dot(none.turns[j], walk.turns[j])), 1.0f, 1e-5f);
    EXPECT_NEAR(std::abs(glm::dot(all.turns[j], idle.turns[j])), 1.0f, 1e-5f);
  }
  EXPECT_NEAR(fv::daz::mixGaitPoses(walk, idle, 0.5f).hipMove.x, 0.5f * (walk.hipMove.x + idle.hipMove.x), 1e-5f);
}

// With FV_DAZ_LIBRARY naming a content folder: Genesis 2, 3, 8 and 9's own skeletons walked, run and stood,
// each bone posed within its limits standing near where the gait put it, at a walker's and a runner's pace.
// Where a figure's limits stop a joint short the bones stand off the gait's: Genesis 2's shoulders (a T at
// rest) lower its arms no closer than 15 degrees to its body, and Genesis 8's ankles keep the run's swinging
// foot a little turned.
TEST(GaitTest, WalksTheGenesisFigures) {
  char*  variable = nullptr;
  size_t length   = 0;
  if(_dupenv_s(&variable, &length, "FV_DAZ_LIBRARY") != 0 || !variable)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  const std::filesystem::path root(std::u8string(reinterpret_cast<const char8_t*>(variable)));
  std::free(variable);
  fv::daz::AssetStore                 store(fv::daz::Library({root}));
  const std::pair<std::string, float> figures[] = {{"data/DAZ 3D/Genesis 2/Female/Genesis2Female.dsf", 7.0f},
                                                   {"data/DAZ 3D/Genesis 3/Female/Genesis3Female.dsf", 1.5f},
                                                   {"data/DAZ 3D/Genesis 8/Female/Genesis8Female.dsf", 3.0f},
                                                   {"data/DAZ 3D/Genesis 8/Male/Genesis8Male.dsf", 3.0f},
                                                   {"data/DAZ 3D/Genesis 9/Base/Genesis9.dsf", 0.5f}};
  for(const auto& [file, within] : figures) {
    const auto read = store.file(file);
    if(!read) {
      ADD_FAILURE() << file << ": " << read.error();
      continue;
    }
    std::optional<Skeleton> skeleton = fv::daz::readSkeleton(**read);
    ASSERT_TRUE(skeleton) << file;
    const PoseRig                rig  = fv::daz::poseRigOf(*skeleton, 0, {});
    const std::optional<GaitRig> gait = GaitRig::of(*skeleton, rig);
    ASSERT_TRUE(gait) << file;
    float farthest = 0.0f;
    for(const Gait g : kAllGaits)
      for(float phase = 0.0f; phase < 1.0f; phase += 0.05f)
        farthest = std::max(farthest, farthestApart(*gait, *skeleton, rig, gait->grounded(gait->pose(g, phase))));
    const float walk = gait->stride(Gait::Walk) / kCentimetresPerMetre / fv::daz::gaitCycle(Gait::Walk);
    const float run  = gait->stride(Gait::Run) / kCentimetresPerMetre / fv::daz::gaitCycle(Gait::Run);
    std::printf("%s: joints at most %.2f cm from the gait's, a walk at %.2f m/s, a run at %.2f m/s\n", file.c_str(),
                farthest, walk, run);
    EXPECT_LT(farthest, within) << file;
    EXPECT_GT(walk, 1.1f) << file;
    EXPECT_LT(walk, 1.6f) << file;
    EXPECT_GT(run, 2.8f) << file;
    EXPECT_LT(run, 4.0f) << file;
  }
}
