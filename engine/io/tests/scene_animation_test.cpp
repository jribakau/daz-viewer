// A scene file's animation: a DAZ figure's as the old app wrote and read it, a model's clip, the user's keys
// and the timeline, read, written over and read back
#include "engine/io/scene_animation.hpp"

#include "engine/io/scene_file.hpp"

#include <gtest/gtest.h>
#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party

#include <fstream>

using fv::io::readSceneFile;
using fv::io::SceneAnimation;
using fv::io::SceneProp;
using Json = nlohmann::ordered_json;

namespace {
std::filesystem::path folder() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_scene_animation";
  std::filesystem::create_directories(path);
  return path;
}
std::filesystem::path writeFile(const std::string& name, const std::string& text) {
  std::ofstream(folder() / name, std::ios::binary) << text;
  return folder() / name;
}
Json jsonOf(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return Json::parse(in);
}

// Two figures as the old app wrote them, each with a DAZ animation on it (by its library path, and by
// its path on disk outside the library), and one whose animation names no file; a model
constexpr char kOldScene[] = R"({"version": 3, "app": "Figure Viewer", "props": [
  {"id": "p:1", "kind": "character", "name": "Leyla", "parent": null, "visible": true,
   "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "e": [0, 0, 0], "s": [1, 1, 1]},
   "source": {"path": null, "rel": "People/Genesis 9/Characters/Leyla 9.duf", "format": "duf"},
   "figure": {"worn": [], "morphs": {}, "pose": [{"bone": "l_forearm", "kind": "rotation", "axis": "z", "value": 40}],
              "animation": {"rel": "People/Genesis 9/Animations/Walk.duf", "time": 1.25, "playing": true,
                            "before": {"bones": {"l_forearm/rotation/z": 10, "Genesis9/scale/general": 1.1, "bad": 3},
                                       "dials": {"Smile": 0.5, "x": "no"}}}}},
  {"id": "p:2", "kind": "figure", "name": "Mia", "parent": null, "visible": true,
   "transform": {"t": [1, 0, 0], "r": [0, 0, 0, 1], "e": [0, 0, 0], "s": [1, 1, 1]},
   "source": {"path": null, "rel": "People/Genesis 9/Genesis 9.duf", "format": "duf"},
   "figure": {"worn": [], "morphs": {}, "pose": [], "animation": {"path": "D:/Mocap/data/../Run.duf", "time": -2}}},
  {"id": "p:3", "kind": "figure", "name": "Ann", "parent": null, "visible": true,
   "transform": {"t": [2, 0, 0], "r": [0, 0, 0, 1], "e": [0, 0, 0], "s": [1, 1, 1]},
   "source": {"path": null, "rel": "People/Genesis 9/Genesis 9.duf", "format": "duf"},
   "figure": {"worn": [], "morphs": {}, "pose": [], "animation": {"time": 3}}},
  {"id": "p:4", "kind": "model", "name": "fox", "parent": null, "visible": true,
   "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "e": [0, 0, 0], "s": [1, 1, 1]},
   "source": {"path": "fox.glb", "rel": null, "format": "glb"}, "model": {"materials": {}}}]})";

fv::io::SceneSave saveOf(const fv::io::SceneFile& file) {
  return {.original = file.json, .props = file.props};
}
}  // namespace

TEST(SceneAnimation, AFiguresAnimationIsReadAsTheOldAppWroteIt) {
  const auto file = readSceneFile(writeFile("old.fvscene", kOldScene));
  ASSERT_TRUE(file.ok()) << file.error;
  ASSERT_EQ(file.props.size(), 4u);
  ASSERT_TRUE(file.props[0].animation && file.props[0].animation->figure);
  const SceneAnimation::Figure& walk = *file.props[0].animation->figure;
  EXPECT_EQ(walk.asset, "People/Genesis 9/Animations/Walk.duf");
  EXPECT_FLOAT_EQ(walk.time, 1.25f);
  EXPECT_TRUE(walk.playing);
  // what it found: the bones' channels by "bone/kind/axis", the dials by name, what isn't either left out
  ASSERT_EQ(walk.bonesBefore.size(), 2u);
  EXPECT_EQ(walk.bonesBefore[0],
            (SceneProp::PoseValue{.bone = "l_forearm", .kind = SceneProp::PoseValue::Kind::Rotation, .axis = 2, .value = 10}));
  EXPECT_EQ(walk.bonesBefore[1].axis, SceneProp::kGeneralScaleAxis);
  EXPECT_EQ(walk.dialsBefore, (std::vector<std::pair<std::string, float>>{{"Smile", 0.5f}}));
  // by its path on disk, at a time of none
  ASSERT_TRUE(file.props[1].animation && file.props[1].animation->figure);
  EXPECT_EQ(file.props[1].animation->figure->path, "D:/Mocap/data/../Run.duf");
  EXPECT_FLOAT_EQ(file.props[1].animation->figure->time, 0.0f);
  EXPECT_FALSE(file.props[1].animation->figure->playing);
  // one that names no file is dropped, said in a note; the model has nothing that moves
  EXPECT_FALSE(file.props[2].animation);
  EXPECT_TRUE(
      std::ranges::any_of(file.notes, [](const std::string& note) { return note.find("Ann") != std::string::npos; }));
  EXPECT_FALSE(file.props[3].animation);
  EXPECT_FALSE(file.playback);  // the old app kept no timeline
}

TEST(SceneAnimation, WrittenItIsTheOldAppsAgainAndThisAppsOwnIsReadBack) {
  const auto file = readSceneFile(writeFile("over.fvscene", kOldScene));
  ASSERT_TRUE(file.ok()) << file.error;
  fv::io::SceneSave save = saveOf(file);
  // the walk on, further on and stopped; the run taken off; the fox's second clip, two keys of its own
  // and a key of Leyla's elbow; the timeline
  SceneAnimation leyla  = *file.props[0].animation;
  leyla.figure->time    = 2.5f;
  leyla.figure->playing = false;
  leyla.poseKeys.push_back({.channel = {.bone = "l_forearm", .kind = SceneProp::PoseValue::Kind::Rotation, .axis = 2},
                            .keys = {{.time = 0.0f, .value = 10.0f, .held = true}, {.time = 1.0f / 3.0f, .value = 50.0f}}});
  save.props[0].animation = std::make_shared<const SceneAnimation>(leyla);
  save.props[1].animation.reset();
  SceneAnimation       fox{.clip = 1};
  fv::scene::Transform there;
  there.translation = glm::vec3(1, 0, 2);
  there.setEuler(glm::vec3(0, 90, 0));
  fox.placementKeys       = {{.time = 0.0f}, {.time = 2.0f, .placement = there}};
  save.props[3].animation = std::make_shared<const SceneAnimation>(fox);
  save.playback           = std::make_shared<const fv::io::ScenePlayback>(
      fv::io::ScenePlayback{.time = 2.5f, .speed = 0.5f, .loop = false, .fps = 24.0f});
  const std::filesystem::path path = folder() / "written.fvscene";
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));

  // as the old app wrote it: its file, its time to the millisecond, whether it plays, what it found
  const Json  json      = jsonOf(path);
  const Json& animation = json["props"][0]["figure"]["animation"];
  EXPECT_EQ(animation["rel"], "People/Genesis 9/Animations/Walk.duf");
  EXPECT_FALSE(animation.contains("path"));
  EXPECT_EQ(animation["time"], 2.5);
  EXPECT_EQ(animation["playing"], false);
  EXPECT_EQ(animation["before"]["bones"]["l_forearm/rotation/z"], 10);
  EXPECT_EQ(animation["before"]["dials"]["Smile"], 0.5);
  EXPECT_FALSE(json["props"][1]["figure"].contains("animation"));
  EXPECT_EQ(json["props"][3]["model"]["clip"], 1);
  EXPECT_FALSE(json["props"][0].contains("model"));

  const auto back = readSceneFile(path);
  ASSERT_TRUE(back.ok()) << back.error;
  ASSERT_TRUE(back.props[0].animation);
  EXPECT_EQ(*back.props[0].animation->figure, *leyla.figure);
  ASSERT_EQ(back.props[0].animation->poseKeys.size(), 1u);
  const auto& keys = back.props[0].animation->poseKeys[0].keys;
  ASSERT_EQ(keys.size(), 2u);
  EXPECT_TRUE(keys[0].held);
  EXPECT_NEAR(keys[1].time, 1.0f / 3.0f, 1e-5f);
  EXPECT_FALSE(back.props[1].animation);
  ASSERT_TRUE(back.props[3].animation);
  EXPECT_EQ(back.props[3].animation->clip, 1);
  ASSERT_EQ(back.props[3].animation->placementKeys.size(), 2u);
  const fv::scene::Transform& read = back.props[3].animation->placementKeys[1].placement;
  EXPECT_NEAR(glm::distance(read.translation, there.translation), 0.0f, 1e-5f);
  EXPECT_NEAR(read.eulerDeg.y, 90.0f, 1e-3f);
  ASSERT_TRUE(back.playback);
  EXPECT_EQ(*back.playback, *save.playback);

  // written again with none of it, it all goes
  fv::io::SceneSave again = saveOf(back);
  for(SceneProp& prop : again.props)
    prop.animation.reset();
  ASSERT_TRUE(fv::io::writeSceneFile(path, again));
  const Json none = jsonOf(path);
  EXPECT_FALSE(none["props"][0]["figure"].contains("animation"));
  EXPECT_FALSE(none["props"][0].contains("keys"));
  EXPECT_FALSE(none["props"][3]["model"].contains("clip"));
  EXPECT_TRUE(none.contains("animation"));  // the timeline, which no save says otherwise of, stays
}

TEST(SceneAnimation, AVamClipOfTheOldAppsIsReadAsOneAndWrittenBackAsItCame) {
  Json json                               = Json::parse(kOldScene);
  Json vam                                = {{"path", "C:/VaM/Saves/scene/Dance.json"},
                                             {"person", "Person"},
                                             {"people", {"Person"}},
                                             {"clip", "Dance 1"},
                                             {"time", 1.5},
                                             {"playing", true},
                                             {"before", {{"bones", Json::object()}}}};
  json["props"][1]["figure"]["animation"] = vam;
  const std::filesystem::path path        = writeFile("vam.fvscene", json.dump());
  const auto                  file        = readSceneFile(path);
  ASSERT_TRUE(file.ok()) << file.error;
  ASSERT_TRUE(file.props[1].animation && file.props[1].animation->figure);
  const SceneAnimation::Figure& read = *file.props[1].animation->figure;
  EXPECT_TRUE(read.vam);
  EXPECT_EQ(read.vamClip, "Dance 1");
  EXPECT_FALSE(file.props[0].animation->figure->vam);  // a DAZ animation's isn't
  // written over with this app's view of it (its time moved): the old app's record stays as it was
  fv::io::SceneSave save    = saveOf(file);
  SceneAnimation    changed = *file.props[1].animation;
  changed.figure->time      = 9.0f;
  save.props[1].animation   = std::make_shared<const SceneAnimation>(changed);
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));
  EXPECT_EQ(jsonOf(path)["props"][1]["figure"]["animation"], vam);
}

TEST(SceneAnimation, APlacementKeyIsKeptAsAPropsTransformIs) {
  Json json                = Json::parse(kOldScene);
  json["props"][3]["keys"] = {
      {"placement",
       {{{"time", 1}, {"t", {1, 2, 3}}, {"r", {0, 0.7071068, 0, 0.7071068}}, {"e", {0, 90, 0}}, {"s", {2, 2, 2}}},
        {{"time", 2}, {"t", {0, 0, 0}}, {"r", {0, 0, 0, 1}}, {"e", {0, 45, 0}}, {"s", {1, 1, 1}}}}}};
  const auto file = readSceneFile(writeFile("keys.fvscene", json.dump()));
  ASSERT_TRUE(file.ok()) << file.error;
  ASSERT_TRUE(file.props[3].animation);
  const auto& keys = file.props[3].animation->placementKeys;
  ASSERT_EQ(keys.size(), 2u);
  EXPECT_EQ(keys[0].placement.translation, glm::vec3(1, 2, 3));
  EXPECT_EQ(keys[0].placement.scale, glm::vec3(2));
  EXPECT_NEAR(keys[0].placement.eulerDeg.y, 90.0f, 1e-4f);
  // angles that aren't its rotation's are worked out from it
  EXPECT_NEAR(keys[1].placement.eulerDeg.y, 0.0f, 1e-4f);
}
