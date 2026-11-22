// Light and camera props, the props' names, parents and kinds, the camera the view looks through and
// the light mix, read from a scene file and written back as the old app wrote them
#include "engine/io/scene_file.hpp"

#include "engine/scene/color.hpp"

#include <gtest/gtest.h>
#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party

#include <cmath>
#include <fstream>
#include <string>

using fv::io::readSceneFile;
using fv::io::SceneFile;
using fv::io::SceneProp;
using fv::io::SceneSave;
using fv::scene::Light;
using fv::scene::LightMix;
using Json = nlohmann::ordered_json;

namespace {

// a folder of the test's own: ctest runs each test in a process of its own, side by side
std::filesystem::path writeFile(const std::string& name, const std::string& text) {
  const std::filesystem::path folder = std::filesystem::path(testing::TempDir()) / "fv_scene_props"
                                       / testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::create_directories(folder);
  std::ofstream(folder / name, std::ios::binary) << text;
  return folder / name;
}

Json jsonOf(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return Json::parse(in);
}

template <class T>
T applied(const fv::io::Changes<T>& changes, T to = {}) {
  changes.applyTo(to);
  return to;
}

// What a save of `file` as it was read is made of (scene_file_test's saveOf)
SceneSave saveOf(const SceneFile& file) {
  fv::scene::Stage stage;
  file.look.applyTo(stage.look);
  file.surroundings.applyTo(stage.surroundings);
  if(file.freeView)
    stage.view = *file.freeView;
  return {.original        = file.json,
          .stage           = stage,
          .activeCamera    = file.activeCamera,
          .wasLook         = stage.look,
          .wasSurroundings = stage.surroundings,
          .wasView         = file.freeView,
          .props           = file.props};
}

// A scene of a lamp, a camera looked through and a group, as the old app wrote one, with what this app
// doesn't read in each
constexpr char kLitScene[] = R"({
  "version": 3, "app": "Figure Viewer",
  "props": [
    {"id": "p:1", "kind": "light", "name": "Key", "parent": "p:3", "bone": "head", "visible": true,
     "transform": {"t": [1, 2, 3], "r": [0, 0, 0, 1], "e": [0, 0, 0], "s": [1, 1, 1]},
     "light": {"type": "spot", "color": "#ffeedd", "intensity": 20, "radius": 0.05, "inner": 0.2, "outer": 0.6,
               "litMode": "only", "litProps": ["p:9"], "shadowMode": "all", "shadowProps": [], "group": 2}},
    {"id": "p:2", "kind": "camera", "name": "Close%20up", "parent": null, "visible": true,
     "transform": {"t": [0, 1.5, 4], "r": [0, 0, 0, 1], "e": [0, 0, 0], "s": [1, 1, 1]},
     "camera": {"focalLength": 85, "dof": true, "fStop": 2.8, "focusMode": "target", "focusDistance": 3, "blades": 0,
                "bladeRotation": 0, "flash": 12, "locked": true, "targetDistance": 2.5}},
    {"id": "p:3", "kind": "group", "name": "Rig", "parent": null, "visible": true,
     "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "e": [0, 0, 0], "s": [1, 1, 1]}}],
  "view": {"active": "p:2", "free": {"position": [0, 1, 6], "target": [0, 1, 0], "up": [0, 1, 0],
           "lens": {"focalLength": 40, "dof": false, "fStop": 2.8, "focusMode": "target", "focusDistance": 3, "blades": 0,
                    "bladeRotation": 0, "flash": 0}}},
  "lighting": {"envSource": "studio", "mix": {"sky": {"on": true, "stops": -1, "tint": "#ffffff"},
               "lamps3": {"on": false, "stops": 2, "tint": "#ff8000"}}, "mixKeep": true}
})";

}  // namespace

TEST(SceneProps, ALightsGroupACamerasLockAndTheCameraLookedThroughAreRead) {
  const SceneFile file = readSceneFile(writeFile("lit.fvscene", kLitScene));
  ASSERT_TRUE(file.ok()) << file.error;
  ASSERT_EQ(file.props.size(), 3u);
  EXPECT_EQ(file.props[0].lightGroup, 2);
  ASSERT_TRUE(file.props[1].camera);
  EXPECT_TRUE(file.props[1].camera->locked);
  EXPECT_FLOAT_EQ(file.props[1].camera->targetDistance, 2.5f);
  EXPECT_EQ(file.props[1].name, "Close up");
  EXPECT_EQ(file.activeCamera, "p:2");
  ASSERT_TRUE(file.view && file.freeView);
  EXPECT_EQ(file.view->eye, glm::vec3(0, 1.5f, 4));  // through the camera
  EXPECT_EQ(file.freeView->eye, glm::vec3(0, 1, 6));
  // the mix: what it gives of a group, the rest as it was
  const fv::scene::Surroundings lit = applied(file.surroundings);
  EXPECT_FLOAT_EQ(lit.mix[LightMix::Group::Sky].stops, -1.0f);
  EXPECT_FALSE(lit.mix[LightMix::Group::Lamps3].on);
  EXPECT_EQ(fv::scene::srgbFromLinear(lit.mix[LightMix::Group::Lamps3].tint), 0xff8000u);
  EXPECT_TRUE(lit.mix[LightMix::Group::Sun].neutral());
}

TEST(SceneProps, AFileWrittenAsItWasReadIsTheSameFile) {
  const std::filesystem::path original = writeFile("lit.fvscene", kLitScene);
  const SceneFile             file     = readSceneFile(original);
  ASSERT_TRUE(file.ok()) << file.error;
  const std::filesystem::path path = writeFile("lit again.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, saveOf(file)));
  EXPECT_EQ(jsonOf(path), jsonOf(original));
}

TEST(SceneProps, WhatChangedOfALightOrACameraIsWrittenOverAndTheRestKept) {
  const SceneFile file = readSceneFile(writeFile("lit.fvscene", kLitScene));
  ASSERT_TRUE(file.ok()) << file.error;
  SceneSave save                           = saveOf(file);
  save.props[0].light->intensity           = 40.0f;
  save.props[0].light->color               = glm::vec3(1.0f, 0.0f, 0.0f);
  save.props[0].lightGroup                 = 1;
  save.props[1].camera->lens.focalLengthMm = 50.0f;
  save.props[1].camera->locked             = false;
  // renamed, put on nothing, and treated as another kind
  save.props[0].name               = "Key 100%";
  save.props[0].parent             = "";
  save.props[2].kindName           = "set";
  const std::filesystem::path path = writeFile("lit edited.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));

  const Json  before = Json::parse(kLitScene), after = jsonOf(path);
  const Json& light = after["props"][0]["light"];
  EXPECT_EQ(light["intensity"], 40);
  EXPECT_EQ(light["color"], "#ff0000");
  EXPECT_EQ(light["group"], 1);
  for(const char* kept : {"type", "radius", "inner", "outer", "litMode", "litProps", "shadowMode"})
    EXPECT_EQ(light[kept], before["props"][0]["light"][kept]) << kept;
  const Json& camera = after["props"][1]["camera"];
  EXPECT_EQ(camera["focalLength"], 50);
  EXPECT_EQ(camera["locked"], false);
  EXPECT_EQ(camera["flash"], 12);  // the camera's flash, which this app doesn't draw, as it was
  EXPECT_EQ(camera["targetDistance"], 2.5);
  EXPECT_EQ(after["props"][0]["name"], "Key 100%25");  // its percent escaped, as the old app wrote names
  EXPECT_TRUE(after["props"][0]["parent"].is_null());
  EXPECT_FALSE(after["props"][0].contains("bone"));  // the old parent's bone goes with it
  EXPECT_EQ(after["props"][2]["kind"], "set");
  EXPECT_EQ(after["props"][1]["name"], "Close%20up");  // not renamed: as the file had it

  const SceneFile again = readSceneFile(path);
  ASSERT_TRUE(again.ok()) << again.error;
  EXPECT_EQ(again.props[0].name, "Key 100%");
  EXPECT_EQ(again.props[0].light, save.props[0].light);
  EXPECT_EQ(again.props[0].lightGroup, 1);
  EXPECT_EQ(again.props[1].camera, save.props[1].camera);
}

TEST(SceneProps, ADirectionalLightsSizeIsWrittenAsTheRadiusItIsReadFrom) {
  const SceneFile file = readSceneFile(writeFile("lit.fvscene", kLitScene));
  ASSERT_TRUE(file.ok()) << file.error;
  SceneSave save                   = saveOf(file);
  save.props[0].light->type        = Light::Type::Directional;
  save.props[0].light->size        = 0.00465f;  // the sun's half a degree
  const std::filesystem::path path = writeFile("sun.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));
  EXPECT_EQ(jsonOf(path)["props"][0]["light"]["type"], "directional");
  EXPECT_NEAR(jsonOf(path)["props"][0]["light"]["radius"].get<double>(), 695653.0, 50.0);
  const SceneFile again = readSceneFile(path);
  ASSERT_TRUE(again.ok()) << again.error;
  EXPECT_NEAR(again.props[0].light->size, 0.00465f, 1e-7f);
}

TEST(SceneProps, NewLightsAndCamerasAreWrittenWholeAsTheOldAppWroteThem) {
  SceneSave save;
  using Kind = SceneProp::Kind;
  SceneProp lamp{.id = "p:1", .kind = Kind::Light, .kindName = "light", .name = "Point light"};
  lamp.light      = Light{.intensity = 20.0f, .size = 0.05f};
  lamp.lightGroup = 1;
  SceneProp camera{.id = "p:2", .kind = Kind::Camera, .kindName = "camera", .name = "Camera"};
  camera.camera     = SceneProp::Camera{.lens = {.focalLengthMm = 35.0f}, .targetDistance = 4.0f, .locked = true};
  save.props        = {lamp, camera};
  save.activeCamera = "p:2";
  const std::filesystem::path path = writeFile("new lit.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));

  const Json  written = jsonOf(path);
  const Json& light   = written["props"][0]["light"];
  for(const char* key :
      {"type", "color", "intensity", "radius", "inner", "outer", "litMode", "litProps", "shadowMode", "shadowProps", "group"})
    EXPECT_TRUE(light.contains(key)) << key;
  EXPECT_EQ(light["litMode"], "all");
  const Json& lens = written["props"][1]["camera"];
  for(const char* key : {"focalLength", "dof", "fStop", "focusMode", "focusDistance", "blades", "bladeRotation",
                         "flash", "locked", "targetDistance"})
    EXPECT_TRUE(lens.contains(key)) << key;
  EXPECT_EQ(written["view"]["active"], "p:2");

  const SceneFile file = readSceneFile(path);
  ASSERT_TRUE(file.ok()) << file.error;
  EXPECT_EQ(file.props[0].light, lamp.light);
  EXPECT_EQ(file.props[0].lightGroup, 1);
  EXPECT_EQ(file.props[1].camera, camera.camera);
  EXPECT_EQ(file.activeCamera, "p:2");
}

TEST(SceneProps, TheFreeViewAndTheCameraLookedThroughAreWrittenEachWhereItChanged) {
  const SceneFile file = readSceneFile(writeFile("lit.fvscene", kLitScene));
  ASSERT_TRUE(file.ok()) << file.error;
  // back to the free view: `active` goes, the free view stays as it was
  SceneSave free                   = saveOf(file);
  free.activeCamera                = "";
  const std::filesystem::path path = writeFile("free.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, free));
  const Json written = jsonOf(path), before = Json::parse(kLitScene);
  EXPECT_TRUE(written["view"]["active"].is_null());
  EXPECT_EQ(written["view"]["free"], before["view"]["free"]);
  // the free view moved, the camera still looked through
  SceneSave moved      = saveOf(file);
  moved.stage.view.eye = {1, 1, 6};
  ASSERT_TRUE(fv::io::writeSceneFile(path, moved));
  EXPECT_EQ(jsonOf(path)["view"]["active"], "p:2");
  EXPECT_EQ(jsonOf(path)["view"]["free"]["position"], Json::parse("[1, 1, 6]"));
}

// A free view that leans (Go to levels the view on a planet's far side) is written with its up as the old
// app wrote the camera's (its lookat's up), and read back leaning as much; one the old app wrote with a
// planet's up there, not across the line of sight, leans as that up does about it
TEST(SceneProps, AFreeViewThatLeansIsWrittenWithItsUpAndReadBackLeaning) {
  const SceneFile file = readSceneFile(writeFile("lit.fvscene", kLitScene));
  ASSERT_TRUE(file.ok()) << file.error;
  SceneSave leaning              = saveOf(file);
  leaning.activeCamera           = "";
  leaning.stage.view.rollDeg     = 34.0f;
  const std::filesystem::path at = writeFile("leaning.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(at, leaning));
  const Json      up = jsonOf(at)["view"]["free"]["up"];
  const glm::vec3 written(up[0].get<float>(), up[1].get<float>(), up[2].get<float>());
  EXPECT_NEAR(glm::distance(written, glm::vec3(fv::scene::cameraToWorld(leaning.stage.view)[1])), 0.0f, 1e-5f);
  const SceneFile again = readSceneFile(at);
  ASSERT_TRUE(again.ok() && again.freeView) << again.error;
  EXPECT_NEAR(again.freeView->rollDeg, 34.0f, 1e-3f);
  // upright, +Y as before
  SceneSave upright          = leaning;
  upright.stage.view.rollDeg = 0.0f;
  upright.stage.view.eye     = {0, 1, 7};
  ASSERT_TRUE(fv::io::writeSceneFile(at, upright));
  EXPECT_EQ(jsonOf(at)["view"]["free"]["up"], Json::parse("[0, 1, 0]"));

  const SceneFile old = readSceneFile(writeFile("old.fvscene", R"({"version": 3,
  "view": {"free": {"position": [0, 1, 4], "target": [0, 1, 0], "up": [0.3, 1, 0.2]}}})"));
  ASSERT_TRUE(old.ok() && old.freeView) << old.error;
  EXPECT_NEAR(old.freeView->rollDeg, glm::degrees(std::atan2(-0.3f, 1.0f)), 1e-3f);
}

TEST(SceneProps, TheMixIsWrittenWholeWhereItChanged) {
  const SceneFile file = readSceneFile(writeFile("lit.fvscene", kLitScene));
  ASSERT_TRUE(file.ok()) << file.error;
  SceneSave save                                           = saveOf(file);
  save.stage.surroundings.mix[LightMix::Group::Glow].stops = 1.5f;
  const std::filesystem::path path                         = writeFile("mixed.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));
  const Json mix = jsonOf(path)["lighting"]["mix"];
  EXPECT_EQ(mix.size(), LightMix::kGroups);
  EXPECT_EQ(mix["glow"]["stops"], 1.5);
  EXPECT_EQ(mix["lamps3"]["tint"], "#ff8000");
  EXPECT_EQ(jsonOf(path)["lighting"]["mixKeep"], true);  // what the app doesn't read of the lighting
  const SceneFile again = readSceneFile(path);
  ASSERT_TRUE(again.ok()) << again.error;
  EXPECT_EQ(applied(again.surroundings).mix, save.stage.surroundings.mix);
}
