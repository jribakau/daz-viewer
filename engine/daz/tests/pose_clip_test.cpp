// A DAZ pose file's keys over time read, put on a figure, and retargeted from the Genesis it was made for;
// with FV_DAZ_LIBRARY, a real Genesis 8 animation on Genesis 9
#include "engine/daz/pose_clip.hpp"

#include "engine/daz/figure.hpp"
#include "engine/daz/retarget.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/quaternion.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>

using fv::daz::AssetStore;
using fv::daz::BoneCurve;
using fv::daz::Library;
using fv::daz::Motion;

namespace {
std::filesystem::path library() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_daz_pose_clip"
                                     / testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::create_directories(path);
  return path;
}
void write(const std::string& file, const std::string& text) {
  const std::filesystem::path path = library() / file;
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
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

// A figure lying on the floor with an arm that bends within limits and can't move, and a dial
void writeFigure() {
  write("data/fig/fig.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 6, "values": [[0, 0, 0], [100, 0, 0], [200, 0, 0], [0, 0, 100], [100, 0, 100], [200, 0, 100]]},
      "polygon_material_groups": {"count": 1, "values": ["Skin"]},
      "polylist": {"count": 2, "values": [[0, 0, 0, 3, 4, 1], [0, 0, 1, 4, 5, 2]]}}],
    "node_library": [{"id": "Fig", "type": "figure"},
      {"id": "arm", "type": "bone", "parent": "#Fig", "center_point": [{"id": "x", "value": 100}],
       "rotation": [{"id": "z", "min": -20, "max": 120, "clamped": true}],
       "translation": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}]}],
    "modifier_library": [{"id": "SkinBinding", "skin": {"geometry": "#body", "joints": [
      {"id": "Fig", "node": "#Fig", "node_weights": {"values": [[0, 1], [3, 1]]}},
      {"id": "arm", "node": "#arm", "node_weights": {"values": [[1, 1], [4, 1], [2, 1], [5, 1]]}}]}}]})");
  write("data/fig/Morphs/Test/Smile.dsf", R"({"modifier_library": [
    {"id": "Smile", "name": "Smile", "parent": "#Fig", "channel": {"id": "value", "value": 0, "min": 0, "max": 1},
     "morph": {"vertex_count": 6, "deltas": {"values": [[0, 0, 5, 0]]}}}]})");
  write("People/Fig.duf", R"({"asset_info": {"type": "figure"}, "scene": {
    "nodes": [{"id": "Fig", "url": "/data/fig/fig.dsf#Fig", "geometries": [{"id": "Fig-1", "url": "/data/fig/fig.dsf#body"}]}],
    "modifiers": [{"id": "SkinBinding", "url": "/data/fig/fig.dsf#SkinBinding"}]}})");
}

// Genesis 8's arm (a bend and a twist bone, each limb) and Genesis 9's (one bone each), both resting along
// x in the same axes, their hips moving: one made for the other's names
const std::string kGenesis8 = R"({"node_library": [
  {"id": "Genesis8Female", "type": "figure"},
  {"id": "hip", "type": "bone", "parent": "#Genesis8Female", "rotation_order": "YZX", "center_point": [{"id": "y", "value": 100}],
   "end_point": [{"id": "y", "value": 110}]},
  {"id": "lShldrBend", "type": "bone", "parent": "#hip", "rotation_order": "XYZ",
   "center_point": [{"id": "x", "value": 20}, {"id": "y", "value": 140}], "end_point": [{"id": "x", "value": 35}, {"id": "y", "value": 140}],
   "rotation": [{"id": "x", "locked": true}]},
  {"id": "lShldrTwist", "type": "bone", "parent": "#lShldrBend", "rotation_order": "XYZ",
   "center_point": [{"id": "x", "value": 35}, {"id": "y", "value": 140}], "end_point": [{"id": "x", "value": 50}, {"id": "y", "value": 140}],
   "rotation": [{"id": "y", "locked": true}, {"id": "z", "locked": true}]},
  {"id": "lForearmBend", "type": "bone", "parent": "#lShldrTwist", "rotation_order": "XYZ",
   "center_point": [{"id": "x", "value": 50}, {"id": "y", "value": 140}], "end_point": [{"id": "x", "value": 65}, {"id": "y", "value": 140}],
   "rotation": [{"id": "x", "locked": true}]},
  {"id": "lForearmTwist", "type": "bone", "parent": "#lForearmBend", "rotation_order": "XYZ",
   "center_point": [{"id": "x", "value": 65}, {"id": "y", "value": 140}], "end_point": [{"id": "x", "value": 80}, {"id": "y", "value": 140}],
   "rotation": [{"id": "y", "locked": true}, {"id": "z", "locked": true}]},
  {"id": "lHand", "type": "bone", "parent": "#lForearmTwist", "rotation_order": "XYZ",
   "center_point": [{"id": "x", "value": 80}, {"id": "y", "value": 140}], "end_point": [{"id": "x", "value": 90}, {"id": "y", "value": 140}]}]})";
const std::string kGenesis9 = R"({"node_library": [
  {"id": "Genesis9", "type": "figure"},
  {"id": "hip", "type": "bone", "parent": "#Genesis9", "rotation_order": "YZX", "center_point": [{"id": "y", "value": 90}],
   "end_point": [{"id": "y", "value": 100}]},
  {"id": "l_upperarm", "type": "bone", "parent": "#hip", "rotation_order": "XYZ",
   "center_point": [{"id": "x", "value": 18}, {"id": "y", "value": 130}], "end_point": [{"id": "x", "value": 46}, {"id": "y", "value": 130}]},
  {"id": "l_forearm", "type": "bone", "parent": "#l_upperarm", "rotation_order": "XYZ",
   "center_point": [{"id": "x", "value": 46}, {"id": "y", "value": 130}], "end_point": [{"id": "x", "value": 72}, {"id": "y", "value": 130}]},
  {"id": "l_hand", "type": "bone", "parent": "#l_forearm", "rotation_order": "XYZ",
   "center_point": [{"id": "x", "value": 72}, {"id": "y", "value": 130}], "end_point": [{"id": "x", "value": 80}, {"id": "y", "value": 130}]}]})";

fv::daz::Skeleton skeletonOf(const std::string& text, const char* name) {
  auto file = fv::daz::DsonFile::parse({reinterpret_cast<const std::byte*>(text.data()), text.size()}, name);
  EXPECT_TRUE(file) << file.error();
  auto skeleton = file ? fv::daz::readSkeleton(**file) : std::nullopt;
  EXPECT_TRUE(skeleton);
  return skeleton ? *skeleton : fv::daz::Skeleton{};
}

const BoneCurve* find(const std::vector<BoneCurve>& curves, std::string_view bone, Motion motion, int axis) {
  const auto at = std::ranges::find_if(curves, [&](const BoneCurve& c) {
    return c.bone == bone && c.motion == motion && c.axis == axis;
  });
  return at == curves.end() ? nullptr : &*at;
}
}  // namespace

TEST(DazPoseFile, ItsKeysComeInTimeOrderAHeldOneHoldsAndAnotherNodesBoneIsCounted) {
  write("Animations/Wave.duf", R"({"asset_info": {"type": "preset_pose"}, "scene": {"animations": [
    {"url": "name://@selection/arm:?rotation/z/value", "keys": [[1, 90], [0, 0, ["constant"]], [2, 0]]},
    {"url": "name://@selection:?translation/y/value", "keys": [[0, 5]]},
    {"url": "name://@selection#Smile:?value", "keys": [[0, 0], [2, 1]]},
    {"url": "name://@selection/arm:?extra/studio_node_channels/channels/Visible/value", "keys": [[0, false]]},
    {"url": "name://Hair#Longer:?value", "keys": [[0, 1]]},
    {"url": "name://Hair/strand:?rotation/x/value", "keys": [[0, 5]]}]}})");
  AssetStore store(Library({library()}));
  const auto read = fv::daz::readPoseFile(store, "Animations/Wave.duf");
  ASSERT_TRUE(read) << read.error();
  EXPECT_TRUE(read->animated);
  EXPECT_EQ(read->unread, 1u);  // the hair's bone; the visibility isn't a number's
  // the hair's dial, by its node's name
  ASSERT_EQ(read->nodeDials.size(), 1u);
  EXPECT_EQ(read->nodeDials[0].node, "Hair");
  EXPECT_EQ(read->nodeDials[0].modifier, "Longer");
  EXPECT_FLOAT_EQ(read->nodeDials[0].curve.at(0.0f), 1.0f);
  ASSERT_EQ(read->bones.size(), 2u);
  const fv::scene::Curve& arm = read->bones[0].curve;
  ASSERT_EQ(arm.keys.size(), 3u);
  EXPECT_TRUE(arm.keys[0].held);
  EXPECT_FLOAT_EQ(arm.at(0.9f), 0.0f);  // held up to the key at 1
  EXPECT_FLOAT_EQ(arm.at(1.5f), 45.0f);
  EXPECT_TRUE(read->bones[1].bone.empty());  // the figure's own
  ASSERT_EQ(read->dials.size(), 1u);
  EXPECT_EQ(read->dials[0].first, "Smile");

  write("Animations/None.duf", R"({"asset_info": {"type": "preset_pose"}, "scene": {}})");
  EXPECT_FALSE(fv::daz::readPoseFile(store, "Animations/None.duf"));
}

TEST(DazPoseFile, OnAFigureItsChannelsAreItsBonesAndDialsAndWhatItHasntIsSkipped) {
  writeFigure();
  write("Animations/Wave.duf", R"({"asset_info": {"type": "preset_pose"}, "scene": {"animations": [
    {"url": "name://@selection/arm:?rotation/z/value", "keys": [[0, 0], [1, 90]]},
    {"url": "name://@selection/arm:?translation/x/value", "keys": [[0, 5]]},
    {"url": "name://@selection:?translation/y/value", "keys": [[0, 0], [3, 20]]},
    {"url": "name://@selection#Smile:?value", "keys": [[0, 0], [2, 1]]},
    {"url": "name://@selection#Frown:?value", "keys": [[0, 1]]},
    {"url": "name://@selection/tail:?rotation/x/value", "keys": [[0, 5]]},
    {"url": "name://@selection/ear:?rotation/x/value", "keys": [[0, 0]]}]}})");
  AssetStore store(Library({library()}));
  const auto loaded = fv::daz::loadAsset(store, {.asset = "People/Fig.duf"});
  ASSERT_TRUE(loaded) << loaded.error();
  ASSERT_TRUE(loaded->figure);
  const auto read = fv::daz::readPoseFile(store, "Animations/Wave.duf");
  ASSERT_TRUE(read) << read.error();
  const fv::daz::FigureClip clip = fv::daz::clipOnFigure(store, *read, "Animations/Wave.duf", *loaded->figure);
  EXPECT_TRUE(clip.madeFor.empty());
  // the arm's bend and the figure's lift; the arm's locked move left out
  ASSERT_EQ(clip.bones.size(), 2u);
  EXPECT_EQ(clip.bones[0].bone, "arm");
  EXPECT_EQ(clip.bones[1].bone, "Fig");
  ASSERT_EQ(clip.dials.size(), 1u);
  EXPECT_EQ(clip.dials[0].first, loaded->figure->nameOf("Smile"));
  EXPECT_EQ(clip.skipped, 2u);  // Frown and the tail, which would pose it; the ear stays at 0
  EXPECT_FLOAT_EQ(clip.duration, 3.0f);
  const std::vector<fv::daz::PoseValue> half = clip.poseAt(0.5f);
  EXPECT_FLOAT_EQ(half[0].value, 45.0f);
  EXPECT_FLOAT_EQ(clip.dialsAt(1.0f)[0].second, 0.5f);
}

TEST(DazRetarget, ABonesNameIsReadAsItsPartWhateverTheGenesisAndAFileFindsTheFigureItWasMadeFor) {
  EXPECT_EQ(fv::daz::readBoneName("lShldrBend").slot, "upperarm");
  EXPECT_EQ(fv::daz::readBoneName("lShldrBend").side, 'l');
  EXPECT_EQ(fv::daz::readBoneName("l_upperarm").slot, "upperarm");
  EXPECT_EQ(fv::daz::readBoneName("r_shoulder").slot, "collar");
  EXPECT_EQ(fv::daz::readBoneName("rSmallToe2_2").slot, "midtoe2");
  EXPECT_EQ(fv::daz::readBoneName("lip").side, 0);  // a lip, not a left "ip"
  const std::vector<std::string> g8{"hip", "lShldrBend", "rThighBend", "chestUpper"};
  const std::vector<std::string> g9{"hip", "l_upperarm", "r_thigh", "spine4"};
  EXPECT_EQ(fv::daz::sourceFigureFor(g9, "People/Genesis 9/Poses/x.duf"), "data/DAZ 3D/Genesis 9/Base/Genesis9.dsf");
  EXPECT_EQ(fv::daz::sourceFigureFor(g8, "People/Genesis 8 Female/Poses/x.duf"), "data/DAZ 3D/Genesis 8/Female/Genesis8Female.dsf");
  EXPECT_EQ(fv::daz::sourceFigureFor(g8, "People/Genesis 8 Male/Poses/x.duf"), "data/DAZ 3D/Genesis 8/Male/Genesis8Male.dsf");
  EXPECT_EQ(fv::daz::sourceFigureFor(std::vector<std::string>{"lHeel", "lShin"}, "x.duf"),
            "data/DAZ 3D/Genesis 3/Female/Genesis3Female.dsf");
  EXPECT_TRUE(fv::daz::sourceFigureFor(std::vector<std::string>{"tail"}, "x.duf").empty());
  EXPECT_EQ(fv::daz::sourceFigureName("data/DAZ 3D/Genesis 8/Female 8_1/Genesis8_1Female.dsf"), "Genesis 8.1 Female");
  EXPECT_EQ(fv::daz::sourceFigureName("data/DAZ 3D/Genesis 9/Base/Genesis9.dsf"), "Genesis 9");
}

TEST(DazRetarget, AGenesis8ArmsBendIsTheGenesis9ArmsAndTheHipsMoveScalesByItsHeight) {
  const fv::daz::Skeleton from  = skeletonOf(kGenesis8, "data/g8.dsf");
  const fv::daz::Skeleton to    = skeletonOf(kGenesis9, "data/g9.dsf");
  const fv::daz::PoseRig  toRig = fv::daz::poseRigOf(to, 0, {});
  const auto curve = [](std::initializer_list<fv::scene::CurveKey> keys) { return fv::scene::Curve{.keys = keys}; };
  const std::vector<BoneCurve> source{{.bone   = "lShldrBend",
                                       .motion = Motion::Rotation,
                                       .axis   = 2,
                                       .curve = curve({{.time = 0.0f, .value = 0.0f}, {.time = 1.0f, .value = 40.0f}})},
                                      {.bone   = "lShldrTwist",
                                       .motion = Motion::Rotation,
                                       .axis   = 0,
                                       .curve = curve({{.time = 0.0f, .value = 0.0f}, {.time = 1.0f, .value = 20.0f}})},
                                      {.bone   = "lForearmBend",
                                       .motion = Motion::Rotation,
                                       .axis   = 2,
                                       .curve = curve({{.time = 0.0f, .value = 0.0f}, {.time = 1.0f, .value = 30.0f}})},
                                      {.bone   = "hip",
                                       .motion = Motion::Translation,
                                       .axis   = 1,
                                       .curve = curve({{.time = 0.0f, .value = 0.0f}, {.time = 1.0f, .value = 10.0f}})}};
  const std::vector<BoneCurve> out   = fv::daz::retargetCurves(source, from, to, toRig);
  const BoneCurve*             bend  = find(out, "l_upperarm", Motion::Rotation, 2);
  const BoneCurve*             twist = find(out, "l_upperarm", Motion::Rotation, 0);
  const BoneCurve*             fore  = find(out, "l_forearm", Motion::Rotation, 2);
  const BoneCurve*             hip   = find(out, "hip", Motion::Translation, 1);
  ASSERT_TRUE(bend && twist && fore && hip);
  // the upper arm takes the bend and its twist bone's twist on its one bone; the forearm its bend; keys of
  // its own between the file's two, a mocap frame apart
  EXPECT_NEAR(bend->curve.at(1.0f), 40.0f, 0.1f);
  EXPECT_NEAR(twist->curve.at(1.0f), 20.0f, 0.1f);
  EXPECT_NEAR(fore->curve.at(1.0f), 30.0f, 0.1f);
  EXPECT_GT(bend->curve.keys.size(), 20u);
  EXPECT_NEAR(bend->curve.at(0.5f), 20.0f, 1.0f);
  // the hip 90 cm up where the source's is 100: its move nine tenths
  EXPECT_NEAR(hip->curve.at(1.0f), 9.0f, 1e-3f);
}

TEST(DazRetarget, AKeyFarOffGetsABoundedNumberOfKeysBetweenAndEnds) {
  const fv::daz::Skeleton from  = skeletonOf(kGenesis8, "data/g8.dsf");
  const fv::daz::Skeleton to    = skeletonOf(kGenesis9, "data/g9.dsf");
  const fv::daz::PoseRig  toRig = fv::daz::poseRigOf(to, 0, {});
  // a malformed time: two million seconds, past where a float stepped by a frame stops moving
  const std::vector<BoneCurve> source{
      {.bone   = "lForearmBend",
       .motion = Motion::Rotation,
       .axis   = 2,
       .curve  = fv::scene::Curve{.keys = {{.time = 0.0f, .value = 0.0f}, {.time = 2.0e6f, .value = 30.0f}}}}};
  const auto                   started = std::chrono::steady_clock::now();
  const std::vector<BoneCurve> out     = fv::daz::retargetCurves(source, from, to, toRig);
  const double     ms   = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  const BoneCurve* fore = find(out, "l_forearm", Motion::Rotation, 2);
  ASSERT_TRUE(fore);
  // ten minutes of keys between at most, then the file's last; its keys in order
  EXPECT_LE(fore->curve.keys.size(), 18002u);
  EXPECT_GT(fore->curve.keys.size(), 2u);
  EXPECT_FLOAT_EQ(fore->curve.keys.back().time, 2.0e6f);
  EXPECT_TRUE(std::ranges::is_sorted(fore->curve.keys, {}, &fv::scene::CurveKey::time));
  std::printf("A key two million seconds off retargeted in %.0f ms (%zu keys)\n", ms, fore->curve.keys.size());
}

// With FV_DAZ_LIBRARY naming a content folder: a Genesis 8 Female animation, 12 s of mocap, put on Genesis 9
// (retargeted from Genesis 8 Female's skeleton, read from the library) and the Genesis 9 one as it is
TEST(DazRetarget, ARealGenesis8AnimationPlaysOnGenesis9) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  constexpr char kG8[] = "People/Genesis 8 Female/Animations/AdultDazAnimation/070_Adult Animations For G8 Female.duf";
  constexpr char kG9[] = "People/Genesis 9/Animations/AdultDazAnimation/070_Adult Animations For G9 Female.duf";
  constexpr char kFigure[] = "People/Genesis 9/Genesis 9.duf";
  AssetStore     store(Library({*root}));
  if(!Library({*root}).find(kG8) || !Library({*root}).find(kG9) || !Library({*root}).find(kFigure))
    GTEST_SKIP() << "the library hasn't the animations or Genesis 9";
  const auto loaded = fv::daz::loadAsset(store, {.asset = kFigure});
  ASSERT_TRUE(loaded) << loaded.error();
  ASSERT_TRUE(loaded->figure);

  const auto started = std::chrono::steady_clock::now();
  const auto g8      = fv::daz::readPoseFile(store, kG8);
  ASSERT_TRUE(g8) << g8.error();
  const auto                read8 = std::chrono::steady_clock::now();
  const fv::daz::FigureClip on9   = fv::daz::clipOnFigure(store, *g8, kG8, *loaded->figure);
  const auto                done  = std::chrono::steady_clock::now();
  std::printf("read in %.0f ms, retargeted in %.0f ms: %zu channels over %.1f s, %zu skipped\n",
              std::chrono::duration<double, std::milli>(read8 - started).count(),
              std::chrono::duration<double, std::milli>(done - read8).count(), on9.bones.size(), double(on9.duration), on9.skipped);
  EXPECT_EQ(on9.madeFor, "Genesis 8 Female");
  EXPECT_GT(on9.bones.size(), 50u);
  EXPECT_NEAR(on9.duration, 12.0f, 0.1f);
  // every channel is the figure's own
  const fv::daz::PoseRig& rig = loaded->figure->poseRig();
  EXPECT_TRUE(std::ranges::all_of(on9.bones, [&](const BoneCurve& c) {
    return rig.find(c.bone) && rig.find(c.bone)->find(c.motion, c.axis);
  }));

  // against the vendor's own Genesis 9 version of the same take, a frame at a time: the trunk and the head
  // (the hip's turns, the spine's and the neck's bends, the shoulders) follow it within a degree or two on
  // average; the limbs part from it by where each generation's bones rest, and their twists most
  const auto g9 = fv::daz::readPoseFile(store, kG9);
  ASSERT_TRUE(g9) << g9.error();
  const fv::daz::FigureClip own       = fv::daz::clipOnFigure(store, *g9, kG9, *loaded->figure);
  const auto                meanApart = [&](std::string_view bone, int axis) {
    const BoneCurve* ours   = find(on9.bones, bone, Motion::Rotation, axis);
    const BoneCurve* theirs = find(own.bones, bone, Motion::Rotation, axis);
    EXPECT_TRUE(ours && theirs) << bone;
    if(!ours || !theirs)
      return 0.0;
    double sum    = 0.0;
    int    frames = 0;
    for(float t = 0.0f; t <= on9.duration; t += 1.0f / 30.0f, ++frames)
      sum += std::abs(ours->curve.at(t) - theirs->curve.at(t));
    return sum / std::max(frames, 1);
  };
  for(const auto& [bone, axis] : std::initializer_list<std::pair<const char*, int>>{
          {"hip", 0}, {"hip", 2}, {"spine1", 0}, {"spine2", 0}, {"neck1", 0}, {"head", 2}, {"l_shoulder", 2}, {"r_shoulder", 2}, {"l_upperarm", 2}}) {
    const double apart = meanApart(bone, axis);
    std::printf("  %s rotation %c: %.2f degrees from the vendor's on average\n", bone, char('x' + axis), apart);
    EXPECT_LT(apart, 2.0) << bone;
  }
  EXPECT_TRUE(own.madeFor.empty());
  EXPECT_GT(own.bones.size(), 50u);
  EXPECT_TRUE(own.animated);
}
