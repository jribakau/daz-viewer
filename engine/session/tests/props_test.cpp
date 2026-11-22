// What is in the scene, edited through the session: props added, removed, copied, grouped, put in others,
// renamed and aimed; a light's light and the light mix; File › New
#include "engine/session/session.hpp"

#include "engine/io/scene_file.hpp"
#include "engine/session/session_props.hpp"

#include <glm/gtc/quaternion.hpp>
#include <gtest/gtest.h>
#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party

#include <chrono>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <mutex>

using fv::session::Display;
using fv::session::Session;
using Json = nlohmann::ordered_json;

namespace {

using namespace std::chrono_literals;

// What the loader and the display hand back for the UI thread, run when the test says
class UiQueue {
public:
  Session::ToUi poster() {
    return [this](std::function<void()> job) {
      std::lock_guard lock(m_mutex);
      m_jobs.push_back(std::move(job));
      m_posted.notify_all();
    };
  }
  bool runNext(std::chrono::milliseconds timeout = 10s) {
    std::function<void()> job;
    {
      std::unique_lock lock(m_mutex);
      if(!m_posted.wait_for(lock, timeout, [this] { return !m_jobs.empty(); }))
        return false;
      job = std::move(m_jobs.front());
      m_jobs.pop_front();
    }
    job();
    return true;
  }

private:
  std::mutex                        m_mutex;
  std::condition_variable           m_posted;
  std::deque<std::function<void()>> m_jobs;
};

// The viewport, as the session sees it: the scenes it was asked to build and the stages it was sent
struct FakeDisplay : Display {
  struct Asked {
    std::shared_ptr<const fv::scene::RenderScene> scene;
    fv::scene::Bounds                             bounds;
    std::function<void(Built)>                    done;
  };
  std::vector<Asked>            scenes;
  std::vector<fv::scene::Stage> stages;

  void setStage(const fv::scene::Stage& stage) override { stages.push_back(stage); }
  void setFraming(const fv::scene::Framing&) override {}
  void setScene(std::shared_ptr<const fv::scene::RenderScene> scene, const fv::scene::Bounds& bounds, std::function<void(Built)> done) override {
    scenes.push_back({std::move(scene), bounds, std::move(done)});
  }
  void setEnvironmentImage(std::shared_ptr<const fv::scene::EnvironmentImage>, std::function<void(std::string)>) override {}
};

// a folder of the test's own: ctest runs each test in a process of its own, side by side
std::filesystem::path folder() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_session_props"
                                     / testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::create_directories(path);
  return path;
}

std::filesystem::path writeText(const std::string& name, const std::string& text) {
  std::ofstream(folder() / name, std::ios::binary) << text;
  return folder() / name;
}

// One triangle, 2 m tall, standing on the floor at x 0 to 1; with an emissive material when `glowing`
std::filesystem::path writeTriangle(bool glowing = false) {
  const float positions[] = {0, 0, 0, 1, 0, 0, 0, 2, 0};
  std::ofstream(folder() / "triangle.bin", std::ios::binary).write(reinterpret_cast<const char*>(positions), sizeof(positions));
  const std::string material = glowing ? R"(, "materials": [{"emissiveFactor": [1, 1, 1]}])" : "";
  const std::string uses     = glowing ? R"(, "material": 0)" : "";
  return writeText(glowing ? "glowing.gltf" : "triangle.gltf",
                   R"({"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}], "meshes": [{"primitives": [{"attributes": {"POSITION": 0})"
                       + uses + R"(}]}],
  "buffers": [{"uri": "triangle.bin", "byteLength": 36}], "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 2, 0]}])"
                       + material + "}");
}

// Has the display build the version on its way and draw it
void drawNext(FakeDisplay& display, UiQueue& ui) {
  const size_t asked = display.scenes.size();
  ASSERT_TRUE(ui.runNext());  // posed and placed: the display is asked to build it
  ASSERT_EQ(display.scenes.size(), asked + 1);
  display.scenes.back().done({.triangles = display.scenes.back().scene->placedTriangleCount()});
  ASSERT_TRUE(ui.runNext());  // built and drawn
}

// A scene of a group 1 m along X holding the triangle 2 m along Z, and a lamp on its own
std::filesystem::path writeRig() {
  const std::string triangle = writeTriangle().generic_string();
  return writeText("rig.fvscene", R"({"version": 3, "props": [
    {"id": "p:1", "kind": "group", "name": "Rig", "parent": null, "visible": true, "transform": {"t": [1, 0, 0], "r": [0, 0, 0, 1], "s": [1, 1, 1]}},
    {"id": "p:2", "kind": "model", "name": "Tri", "parent": "p:1", "visible": true,
     "transform": {"t": [0, 0, 2], "r": [0, 0, 0, 1], "s": [1, 1, 1]}, "source": {"path": ")"
                                      + triangle + R"(", "rel": null, "format": "gltf"}},
    {"id": "p:3", "kind": "light", "name": "Lamp", "parent": null, "visible": true,
     "transform": {"t": [0, 3, 0], "r": [0, 0, 0, 1], "s": [1, 1, 1]}, "light": {"type": "point", "intensity": 6, "group": 1}}]})");
}

// Opens `path` and draws it
void openAndDraw(Session& session, FakeDisplay& display, UiQueue& ui, const std::filesystem::path& path) {
  session.open(path);
  ASSERT_TRUE(ui.runNext());  // read: the document
  drawNext(display, ui);
}

uint32_t idOf(const Session& session, const std::string& name) {
  for(const fv::doc::Prop& prop : session.document().scene->props)
    if(prop.name == name)
      return prop.id;
  return 0;
}

glm::vec3 worldPlace(const Session& session, uint32_t id) {
  const fv::doc::Scene& scene = *session.document().scene;
  return glm::vec3(fv::doc::toWorld(scene, *scene.find(id))[3]);
}

}  // namespace

TEST(SessionProps, ACameraFromTheViewAndALightAreAddedAsUndoStepsAndSelected) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setViewSize(1200.0f, 800.0f);
  openAndDraw(session, display, ui, writeTriangle());
  const fv::scene::CameraView view = session.document().stage.view;

  const uint32_t camera = session.addCamera();
  const auto*    added  = session.document().scene->find(camera);
  ASSERT_TRUE(added && added->camera);
  EXPECT_EQ(added->kind, fv::doc::Prop::Kind::Camera);
  EXPECT_EQ(added->kindName, "camera");
  EXPECT_EQ(added->name, "Camera");
  EXPECT_EQ(added->camera->lens, view.lens);
  EXPECT_NEAR(added->camera->targetDistance, glm::distance(view.eye, view.target), 1e-4f);
  EXPECT_NEAR(glm::distance(worldPlace(session, camera), view.eye), 0.0f, 1e-4f);
  // looking down its -Z at what the view looks at
  const glm::mat4 world = fv::doc::toWorld(*session.document().scene, *added);
  EXPECT_NEAR(glm::distance(-glm::normalize(glm::vec3(world[2])), glm::normalize(view.target - view.eye)), 0.0f, 1e-4f);
  EXPECT_EQ(session.selected(), camera);
  EXPECT_EQ(session.history().undoLabel(), "Add Camera");
  EXPECT_EQ(session.addCamera(), camera + 1);
  EXPECT_EQ(session.document().scene->find(camera + 1)->name, "Camera 2");

  const uint32_t spot = session.addLight(fv::scene::Light::Type::Spot);
  const auto*    lamp = session.document().scene->find(spot);
  ASSERT_TRUE(lamp && lamp->light && lamp->model);
  EXPECT_EQ(lamp->name, "Spot light");
  EXPECT_FLOAT_EQ(lamp->light->light.intensity, 20.0f);
  // a metre and a half above what the view looks at, and a metre toward the eye
  EXPECT_NEAR(glm::distance(worldPlace(session, spot), view.target + glm::vec3(0, 1.5f, 0) + glm::normalize(view.eye - view.target)),
              0.0f, 1e-4f);
  // drawn: its light where it stands, shining at the view's target
  drawNext(display, ui);
  const auto& lights = display.scenes.back().scene->lights;
  ASSERT_EQ(lights.size(), 1u);
  EXPECT_EQ(lights[0].light.type, fv::scene::Light::Type::Spot);
  EXPECT_NEAR(glm::dot(lights[0].direction, glm::normalize(view.target - lights[0].position)), 1.0f, 1e-4f);
  const uint32_t sun = session.addLight(fv::scene::Light::Type::Directional);
  EXPECT_FLOAT_EQ(session.document().scene->find(sun)->light->light.intensity, 3.0f);

  session.undo();
  session.undo();
  EXPECT_FALSE(session.document().scene->find(spot));
}

TEST(SessionProps, WhatStoodInARemovedPropStaysWhereItIsAndAnUndoBringsItBack) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndDraw(session, display, ui, writeRig());
  const uint32_t  rig = idOf(session, "Rig"), tri = idOf(session, "Tri");
  const glm::vec3 at = worldPlace(session, tri);
  EXPECT_EQ(at, glm::vec3(1, 0, 2));
  const auto before = session.document().scene;

  session.setSelected(rig);
  session.removeProps({rig});
  EXPECT_FALSE(session.document().scene->find(rig));
  EXPECT_EQ(session.document().scene->find(tri)->parent, fv::doc::kNoParent);
  EXPECT_NEAR(glm::distance(worldPlace(session, tri), at), 0.0f, 1e-5f);
  EXPECT_EQ(session.selected(), 0u);  // it went with its prop
  EXPECT_EQ(session.history().undoLabel(), "Remove Rig");
  session.undo();
  EXPECT_EQ(session.document().scene, before);

  // several at once, one step
  session.removeProps({rig, tri, idOf(session, "Lamp")});
  EXPECT_TRUE(session.document().scene->props.empty());
  EXPECT_EQ(session.history().undoLabel(), "Remove 3 props");
}

TEST(SessionProps, ACopySharesItsModelAndAGroupsHoldsCopiesOfWhatStandsInIt) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndDraw(session, display, ui, writeRig());
  const uint32_t rig = idOf(session, "Rig"), tri = idOf(session, "Tri");
  // the group and what stands in it chosen: the group copied once, its copy holding the triangle's
  const std::vector<uint32_t> copies = session.duplicateProps({tri, rig});
  ASSERT_EQ(copies.size(), 1u);
  const fv::doc::Scene& scene = *session.document().scene;
  ASSERT_EQ(scene.props.size(), 5u);
  const fv::doc::Prop& rig2 = *scene.find(copies[0]);
  EXPECT_EQ(rig2.name, "Rig 2");
  EXPECT_TRUE(rig2.fileId.empty());  // a record of its own in the file, made from its original's
  EXPECT_EQ(rig2.copyOf, "p:1");
  const fv::doc::Prop& tri2 = scene.props.back();
  EXPECT_EQ(tri2.name, "Tri 2");
  EXPECT_EQ(tri2.parent, rig2.id);
  EXPECT_EQ(tri2.model, scene.find(tri)->model);
  EXPECT_EQ(session.selected(), rig2.id);
  EXPECT_EQ(session.history().undoLabel(), "Duplicate Rig");
  // drawn twice where the first is
  drawNext(display, ui);
  EXPECT_EQ(display.scenes.back().scene->placedTriangleCount(), 2u);
}

TEST(SessionProps, AGroupStandsUnderWhatItHoldsAndUngroupingLeavesItWhereItWas) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndDraw(session, display, ui, writeRig());
  const uint32_t tri = idOf(session, "Tri"), lamp = idOf(session, "Lamp");
  // the triangle out of its group first, then a group of it: at its bottom middle as drawn
  session.setParent({tri}, fv::doc::kNoParent);
  EXPECT_EQ(session.history().undoLabel(), "Take Tri out to the world");
  EXPECT_NEAR(glm::distance(worldPlace(session, tri), glm::vec3(1, 0, 2)), 0.0f, 1e-5f);
  const uint32_t group = session.addGroup({tri, lamp});
  EXPECT_EQ(session.history().undoLabel(), "Group 2 props");
  EXPECT_EQ(session.document().scene->find(group)->name, "Group");
  EXPECT_NEAR(glm::distance(worldPlace(session, group), glm::vec3(1.5f, 0.0f, 2.0f)), 0.0f, 1e-5f);
  EXPECT_EQ(session.document().scene->find(tri)->parent, group);
  EXPECT_NEAR(glm::distance(worldPlace(session, tri), glm::vec3(1, 0, 2)), 0.0f, 1e-5f);
  EXPECT_NEAR(glm::distance(worldPlace(session, lamp), glm::vec3(0, 3, 0)), 0.0f, 1e-5f);
  EXPECT_EQ(session.selected(), group);

  session.ungroup(group);
  EXPECT_FALSE(session.document().scene->find(group));
  EXPECT_EQ(session.document().scene->find(tri)->parent, fv::doc::kNoParent);
  EXPECT_NEAR(glm::distance(worldPlace(session, tri), glm::vec3(1, 0, 2)), 0.0f, 1e-5f);
  EXPECT_EQ(session.history().undoLabel(), "Ungroup Group");
}

TEST(SessionProps, APropIsntPutInWhatStandsInItAndIsRenamedAndShownAsOneStep) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndDraw(session, display, ui, writeRig());
  const uint32_t rig = idOf(session, "Rig"), tri = idOf(session, "Tri"), lamp = idOf(session, "Lamp");
  const auto     before = session.document().scene;
  session.setParent({rig}, tri);  // a loop
  session.setParent({rig}, rig);
  EXPECT_EQ(session.document().scene, before);
  session.setParent({lamp}, tri);
  EXPECT_EQ(session.history().undoLabel(), "Put Lamp in Tri");
  EXPECT_NEAR(glm::distance(worldPlace(session, lamp), glm::vec3(0, 3, 0)), 0.0f, 1e-5f);

  session.renameProp(tri, "  Wedge ");
  EXPECT_EQ(session.document().scene->find(tri)->name, "Wedge");
  session.renameProp(tri, "   ");
  EXPECT_EQ(session.document().scene->find(tri)->name, "Wedge");

  session.setShown(std::vector<uint32_t>{rig, lamp}, false);
  EXPECT_FALSE(session.document().scene->find(rig)->shown);
  EXPECT_FALSE(session.document().scene->find(lamp)->shown);
  EXPECT_EQ(session.history().undoLabel(), "Hide 2 props");
}

TEST(SessionProps, ALightAimedAndEditedIsMadeAgainItsDragOneStep) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndDraw(session, display, ui, writeRig());
  const uint32_t lamp = idOf(session, "Lamp"), tri = idOf(session, "Tri");
  session.aimAt(lamp, tri);
  EXPECT_EQ(session.history().undoLabel(), "Aim Lamp at Tri");
  const glm::mat4 world = fv::doc::toWorld(*session.document().scene, *session.document().scene->find(lamp));
  // its -Z at the triangle's middle, as drawn
  const glm::vec3 middle(1.5f, 1.0f, 2.0f);
  EXPECT_NEAR(glm::dot(-glm::normalize(glm::vec3(world[2])), glm::normalize(middle - glm::vec3(0, 3, 0))), 1.0f, 1e-5f);

  fv::doc::PropLight light = *session.document().scene->find(lamp)->light;
  EXPECT_EQ(light.group, 1);
  for(float intensity : {10.0f, 12.0f, 14.0f}) {
    light.light.intensity = intensity;
    session.setLight(lamp, light);
  }
  EXPECT_FLOAT_EQ(session.document().scene->find(lamp)->model->lights[0].light.intensity, 14.0f);
  session.undo();  // the drag
  EXPECT_FLOAT_EQ(session.document().scene->find(lamp)->light->light.intensity, 6.0f);
  session.undo();  // the aim
  EXPECT_FALSE(session.history().canUndo());
}

TEST(SessionProps, TheLightMixScalesTheLampsByTheirGroupAndTheGlowAndIsDrawnAgain) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndDraw(session, display, ui, writeRig());
  session.addModel(writeTriangle(true));
  ASSERT_TRUE(ui.runNext());  // read: an undo step
  EXPECT_EQ(session.history().undoLabel(), "Add glowing.gltf");
  drawNext(display, ui);
  const auto glowOf = [&] {
    for(const auto& material : display.scenes.back().scene->materials)
      if(material.emits())
        return material.emissive.x;
    return 0.0f;
  };
  EXPECT_FLOAT_EQ(glowOf(), 1.0f);
  EXPECT_FLOAT_EQ(display.scenes.back().scene->lights[0].light.intensity, 6.0f);

  using Group                           = fv::scene::LightMix::Group;
  fv::scene::Surroundings surroundings  = session.document().stage.surroundings;
  surroundings.mix[Group::Lamps2].stops = 1.0f;  // the lamp's group
  surroundings.mix[Group::Lamps].stops  = 3.0f;  // not its group
  surroundings.mix[Group::Glow].tint    = glm::vec3(0.5f, 0.25f, 1.0f);
  session.setSurroundings(surroundings);  // the scene drawn again with it
  drawNext(display, ui);
  EXPECT_FLOAT_EQ(display.scenes.back().scene->lights[0].light.intensity, 12.0f);
  EXPECT_FLOAT_EQ(glowOf(), 0.5f);
  // the sky and the sun are the renderer's: no scene drawn again for them
  const size_t drawn              = display.scenes.size();
  surroundings.mix[Group::Sun].on = false;
  session.setSurroundings(surroundings);
  EXPECT_FALSE(ui.runNext(100ms));
  EXPECT_EQ(display.scenes.size(), drawn);
  EXPECT_FALSE(display.stages.back().surroundings.mix[Group::Sun].on);
}

TEST(SessionProps, ASaveWritesTheLightsTheCamerasAndTheGroupsAsTheOldAppDid) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setViewSize(1200.0f, 800.0f);
  openAndDraw(session, display, ui, writeRig());
  const uint32_t     lamp  = idOf(session, "Lamp");
  fv::doc::PropLight light = *session.document().scene->find(lamp)->light;
  light.light.color        = glm::vec3(1.0f, 0.0f, 0.0f);
  session.setLight(lamp, light);
  session.renameProp(idOf(session, "Rig"), "Stand");
  session.addCamera();
  const std::filesystem::path path = folder() / "rig saved.fvscene";
  ASSERT_EQ(session.save(path), "");
  std::ifstream in(path, std::ios::binary);
  const Json    file = Json::parse(in);
  EXPECT_EQ(file["props"][0]["name"], "Stand");
  EXPECT_EQ(file["props"][2]["light"]["color"], "#ff0000");
  EXPECT_EQ(file["props"][2]["light"]["group"], 1);
  EXPECT_EQ(file["props"][3]["kind"], "camera");
  EXPECT_TRUE(file["props"][3]["camera"].contains("targetDistance"));

  const fv::io::SceneFile again = fv::io::readSceneFile(path);
  ASSERT_TRUE(again.ok()) << again.error;
  ASSERT_EQ(again.props.size(), 4u);
  EXPECT_EQ(again.props[2].light->color, glm::vec3(1, 0, 0));
  EXPECT_EQ(again.props[3].camera->lens, session.document().stage.view.lens);
}

TEST(SessionProps, AnIsolatedPropAndWhatStandsInItAreDrawnAloneUntilItGoes) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndDraw(session, display, ui, writeRig());
  const uint32_t rig = idOf(session, "Rig"), lamp = idOf(session, "Lamp");
  session.setIsolated({lamp});
  EXPECT_FALSE(session.history().canUndo());  // not an edit
  drawNext(display, ui);
  EXPECT_EQ(display.scenes.back().scene->placedTriangleCount(), 0u);
  EXPECT_EQ(display.scenes.back().scene->lights.size(), 1u);
  session.setIsolated({rig});  // the group, and the triangle in it
  drawNext(display, ui);
  EXPECT_EQ(display.scenes.back().scene->placedTriangleCount(), 1u);
  EXPECT_TRUE(display.scenes.back().scene->lights.empty());
  // gone, everything is drawn again
  session.removeProps({rig});
  drawNext(display, ui);
  EXPECT_TRUE(session.isolated().empty());
  EXPECT_EQ(display.scenes.back().scene->placedTriangleCount(), 1u);
  EXPECT_EQ(display.scenes.back().scene->lights.size(), 1u);
}

TEST(SessionProps, ANewDocumentTakesThePropsOutAnUndoBringsThemBackAndTheStageStays) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setViewSize(1200.0f, 800.0f);
  openAndDraw(session, display, ui, writeRig());
  fv::scene::Look look;
  look.exposure = 3.0f;
  session.setLook(look);
  fv::scene::Lens lens;
  lens.focalLengthMm = 85.0f;
  session.setLens(lens);
  fv::scene::Surroundings surroundings = session.document().stage.surroundings;
  surroundings.environment.intensity   = 2.0f;
  surroundings.mix.levels[0].stops     = 1.0f;
  session.setSurroundings(surroundings);
  session.setIsolated({idOf(session, "Lamp")});
  drawNext(display, ui);
  const auto before = session.document().scene;

  session.newDocument();
  EXPECT_TRUE(session.document().scene->props.empty());
  EXPECT_EQ(session.history().undoLabel(), "Clear the scene");
  EXPECT_FALSE(session.modified());
  EXPECT_TRUE(session.scenePath().empty());  // a save asks where
  EXPECT_TRUE(session.isolated().empty());
  // the look, the light and the lens as they were
  EXPECT_EQ(session.document().stage.look, look);
  EXPECT_EQ(session.document().stage.surroundings, surroundings);
  EXPECT_FLOAT_EQ(session.document().stage.view.lens.focalLengthMm, 85.0f);
  drawNext(display, ui);
  EXPECT_EQ(display.scenes.back().scene->placedTriangleCount(), 0u);

  session.undo();
  EXPECT_EQ(session.document().scene, before);
  EXPECT_TRUE(session.modified());  // not saved anywhere yet
  EXPECT_TRUE(session.scenePath().empty());
  drawNext(display, ui);
  EXPECT_EQ(display.scenes.back().scene->placedTriangleCount(), 1u);  // nothing isolated
}

TEST(SessionProps, ACopyOfAPropNotReadYetIsSavedOverACopyOfItsRecord) {
  FakeDisplay       display;
  UiQueue           ui;
  Session           session(display, ui.poster());
  const std::string triangle = writeTriangle().generic_string();
  // hidden, so not read: what the app doesn't read of its record (its materials, its nodes, a field of
  // another app) is the record's alone
  const std::filesystem::path path = writeText("hidden.fvscene", R"({"version": 3, "props": [
    {"id": "p:1", "kind": "model", "name": "Tri", "parent": null, "visible": false,
     "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "s": [1, 1, 1]},
     "source": {"path": ")" + triangle + R"(", "rel": null, "format": "gltf"},
     "model": {"materials": {"0": {"edits": {"roughness": 0.25}}}}, "nodes": {"0": {"visible": false}}, "custom": 7}]})");
  session.open(path);
  ASSERT_TRUE(ui.runNext());
  const uint32_t tri = idOf(session, "Tri");
  ASSERT_FALSE(session.document().scene->find(tri)->model);
  const std::vector<uint32_t> copies = session.duplicateProps({tri});
  ASSERT_EQ(copies.size(), 1u);
  fv::scene::Transform moved;
  moved.translation = {2, 0, 0};
  session.setPlacement(copies[0], moved);
  ASSERT_EQ(session.save(path), "");

  std::ifstream in(path, std::ios::binary);
  const Json    file = Json::parse(in);
  ASSERT_EQ(file["props"].size(), 2u);
  const Json& copy = file["props"][1];
  EXPECT_NE(copy["id"], "p:1");
  EXPECT_EQ(copy["name"], "Tri 2");
  EXPECT_EQ(copy["visible"], false);
  EXPECT_EQ(copy["transform"]["t"], Json::parse("[2, 0, 0]"));
  EXPECT_EQ(copy["source"], file["props"][0]["source"]);
  EXPECT_EQ(copy["model"], file["props"][0]["model"]);
  EXPECT_EQ(copy["nodes"], file["props"][0]["nodes"]);
  EXPECT_EQ(copy["custom"], 7);
  // read back: the copy is a prop of its own, from the same file
  const fv::io::SceneFile again = fv::io::readSceneFile(path);
  ASSERT_TRUE(again.ok()) << again.error;
  ASSERT_EQ(again.props.size(), 2u);
  EXPECT_EQ(again.props[1].file, again.props[0].file);
  EXPECT_EQ(again.props[1].materials, again.props[0].materials);
}

TEST(SessionProps, ANewPropIsNeverSavedOverTheRecordOfOneRemovedAndKeepsItsRecordId) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setViewSize(1200.0f, 800.0f);
  // ids with a gap, as an old app's file has after removals: p:1, p:2, p:3, p:7 (props 1 to 4 here)
  const std::string triangle = writeTriangle().generic_string();
  const std::filesystem::path path = writeText("gap.fvscene", R"({"version": 3, "props": [
    {"id": "p:1", "kind": "group", "name": "A", "parent": null, "visible": true, "transform": {}},
    {"id": "p:2", "kind": "group", "name": "B", "parent": null, "visible": true, "transform": {}},
    {"id": "p:3", "kind": "group", "name": "C", "parent": null, "visible": true, "transform": {}},
    {"id": "p:7", "kind": "model", "name": "Gone", "parent": null, "visible": false, "transform": {},
     "source": {"path": ")" + triangle + R"(", "rel": null, "format": "gltf"}}]})");
  session.open(path);
  ASSERT_TRUE(ui.runNext());
  session.removeProps({idOf(session, "Gone")});
  session.addCamera();  // props 5, 6 and 7
  session.addCamera();
  const uint32_t third = session.addCamera();
  ASSERT_EQ(third, 7u);
  ASSERT_EQ(session.save(path), "");
  const auto records = [&] {
    std::ifstream in(path, std::ios::binary);
    return Json::parse(in)["props"];
  };
  Json saved = records();
  ASSERT_EQ(saved.size(), 6u);
  EXPECT_NE(saved[5]["id"], "p:7");
  EXPECT_FALSE(saved[5].contains("source"));  // a camera's record, not the removed model's
  // saved again, each keeps its id; and a copy of a new one is made from the record it was given
  const std::vector<std::string> ids = {saved[3]["id"].get<std::string>(), saved[4]["id"].get<std::string>(),
                                        saved[5]["id"].get<std::string>()};
  session.duplicateProps({third});
  EXPECT_EQ(session.document().scene->props.back().copyOf, ids[2]);
  ASSERT_EQ(session.save(path), "");
  saved = records();
  ASSERT_EQ(saved.size(), 7u);
  for(size_t i = 0; i < ids.size(); ++i)
    EXPECT_EQ(saved[3 + i]["id"], ids[i]);
  size_t ofCopysId = 0;
  for(size_t i = 0; i < saved.size(); ++i)
    ofCopysId += saved[i]["id"] == saved[6]["id"] ? 1 : 0;
  EXPECT_EQ(ofCopysId, 1u);
}

TEST(SessionProps, ACopyThroughALoopOfParentsEnds) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  // A stands in B and B in A: a file may hold it, and it is drawn and listed all the same
  session.open(writeText("loop.fvscene", R"({"version": 3, "props": [
    {"id": "p:1", "kind": "group", "name": "A", "parent": "p:2", "visible": true, "transform": {}},
    {"id": "p:2", "kind": "group", "name": "B", "parent": "p:1", "visible": true, "transform": {}}]})"));
  ASSERT_TRUE(ui.runNext());
  const std::vector<uint32_t> copies = session.duplicateProps({idOf(session, "A")});
  ASSERT_EQ(copies.size(), 1u);
  EXPECT_EQ(session.document().scene->props.size(), 4u);  // A's copy, and B's in it, each once
  EXPECT_EQ(session.document().scene->props.back().parent, copies[0]);
}

TEST(SessionProps, WhatStandsInAnotherOfThePropsMovedGoesWithIt) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndDraw(session, display, ui, writeRig());
  const uint32_t rig = idOf(session, "Rig"), tri = idOf(session, "Tri"), lamp = idOf(session, "Lamp");
  session.setParent({rig, tri}, lamp);
  EXPECT_EQ(session.history().undoLabel(), "Put Rig in Lamp");
  EXPECT_EQ(session.document().scene->find(rig)->parent, lamp);
  EXPECT_EQ(session.document().scene->find(tri)->parent, rig);  // still in its group
  EXPECT_NEAR(glm::distance(worldPlace(session, tri), glm::vec3(1, 0, 2)), 0.0f, 1e-5f);
}

TEST(SessionProps, WhatStoodInAPropRemovedStandsInTheWorldAsTheOldAppHadIt) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.open(writeText("nested.fvscene", R"({"version": 3, "props": [
    {"id": "p:1", "kind": "group", "name": "A", "parent": null, "visible": true, "transform": {"t": [1, 0, 0]}},
    {"id": "p:2", "kind": "group", "name": "B", "parent": "p:1", "visible": true, "transform": {"t": [0, 1, 0]}},
    {"id": "p:3", "kind": "light", "name": "Lamp", "parent": "p:2", "visible": true, "transform": {"t": [0, 0, 1]},
     "light": {"type": "point"}}]})"));
  ASSERT_TRUE(ui.runNext());
  const uint32_t lamp = idOf(session, "Lamp");
  session.removeProps({idOf(session, "B")});
  EXPECT_EQ(session.document().scene->find(lamp)->parent, fv::doc::kNoParent);
  EXPECT_NEAR(glm::distance(worldPlace(session, lamp), glm::vec3(1, 1, 1)), 0.0f, 1e-5f);
}

TEST(SessionProps, ALightMixOrALightDraggedWhileTheSceneIsFlattenedIsDrawnOnTheWay) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndDraw(session, display, ui, writeRig());
  const uint32_t lamp       = idOf(session, "Lamp");
  const auto     drawnLight = [&] { return display.scenes.back().scene->lights[0].light.intensity; };
  using Group               = fv::scene::LightMix::Group;
  // the mix moved twice while its first flatten is on its way: the first drawn, then the second
  fv::scene::Surroundings surroundings  = session.document().stage.surroundings;
  surroundings.mix[Group::Lamps2].stops = 1.0f;
  session.setSurroundings(surroundings);
  surroundings.mix[Group::Lamps2].stops = 2.0f;
  session.setSurroundings(surroundings);
  drawNext(display, ui);
  EXPECT_FLOAT_EQ(drawnLight(), 12.0f);
  drawNext(display, ui);
  EXPECT_FLOAT_EQ(drawnLight(), 24.0f);
  // a light's strength likewise
  fv::doc::PropLight light = *session.document().scene->find(lamp)->light;
  light.light.intensity    = 10.0f;
  session.setLight(lamp, light);
  light.light.intensity = 20.0f;
  session.setLight(lamp, light);
  drawNext(display, ui);
  EXPECT_FLOAT_EQ(drawnLight(), 40.0f);
  drawNext(display, ui);
  EXPECT_FLOAT_EQ(drawnLight(), 80.0f);
}

TEST(SessionProps, ADazPropOfNoKindIsTakenAsTheOldRendererClassifiedIt) {
  using fv::session::detail::dazKindName;
  EXPECT_EQ(dazKindName("figure", "People/Genesis 9/Genesis 9.duf", nullptr), "character");
  EXPECT_EQ(dazKindName("figure", "/Animals/Horse/Horse.duf", nullptr), "creature");
  EXPECT_EQ(dazKindName("figure", "Vehicles/Car/Car.duf", nullptr), "vehicle");
  EXPECT_EQ(dazKindName("figure", "Environments/Room/Room.duf", nullptr), "set");
  EXPECT_EQ(dazKindName("figure", "Scenes/Night.duf", nullptr), "set");
  EXPECT_EQ(dazKindName("figure", "Props/Chair.duf", nullptr), "prop");
  EXPECT_EQ(dazKindName("", "Props/Chair.duf", nullptr, "set"), "set");  // the Library's reading of a prop
  EXPECT_EQ(dazKindName("", "People/Genesis 9/Genesis 9.duf", nullptr, "prop"), "character");
  // a kind a file names stands
  EXPECT_EQ(dazKindName("prop", "People/Genesis 9/Genesis 9.duf", nullptr), "prop");
  EXPECT_EQ(dazKindName("vehicle", "Props/Chair.duf", nullptr), "vehicle");
}

TEST(SessionProps, AVersion2FilesFigureFromARealLibraryIsTakenAsACharacter) {
  char*  variable = nullptr;
  size_t length   = 0;
  if(_dupenv_s(&variable, &length, "FV_DAZ_LIBRARY") != 0 || !variable)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  const std::filesystem::path root(std::u8string(reinterpret_cast<const char8_t*>(variable)));
  std::free(variable);
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({root});
  // a version 2 file named every DAZ prop a figure
  session.open(writeText("v2.fvscene", R"({"version": 2, "props": [
    {"id": "p:1", "kind": "figure", "name": "Genesis 9", "parent": null, "visible": true, "transform": {},
     "source": {"path": null, "rel": "People/Genesis 9/Genesis 9.duf", "format": "duf"}}]})"));
  ASSERT_TRUE(ui.runNext(std::chrono::minutes(2)));
  const fv::doc::Prop& figure = session.document().scene->props.at(0);
  ASSERT_TRUE(figure.figure);
  EXPECT_EQ(figure.kindName, "character");
  // its rig says so wherever it lies
  EXPECT_EQ(fv::session::detail::dazKindName("figure", "Elsewhere/G9.duf", figure.figure.get()), "character");
}

TEST(SessionProps, TheFramedAndAimedAtAreWhatDrawsAndWhatHoldsIt) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndDraw(session, display, ui, writeRig());
  const std::set<uint32_t> drawn = session.propsDrawn();
  EXPECT_EQ(drawn, (std::set<uint32_t>{idOf(session, "Rig"), idOf(session, "Tri")}));
}

TEST(SessionProps, AKeyedPropPutInAnotherOrGroupedOrLeftByItsParentKeepsWhereItsKeysStandIt) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndDraw(session, display, ui, writeRig());
  const uint32_t rig = idOf(session, "Rig"), lamp = idOf(session, "Lamp");
  // the rig keyed from 1 m along x to 3 m over a second; the lamp from above the world's middle to 2 m
  // along x
  const auto keyTo = [&](uint32_t id, glm::vec3 at) {
    fv::scene::Transform placed = session.document().scene->find(id)->placement;
    placed.translation          = at;
    session.setPlacement(id, placed);
  };
  session.seek(0.0f);
  session.setKey(rig);
  session.setKey(lamp);
  session.seek(1.0f);
  keyTo(rig, glm::vec3(3, 0, 0));
  keyTo(lamp, glm::vec3(2, 3, 0));
  ASSERT_EQ(session.document().scene->find(lamp)->animation->keys.placement.size(), 2u);
  const auto expectLamp = [&](const char* step) {
    for(const auto& [time, world] :
        {std::pair{0.0f, glm::vec3(0, 3, 0)}, std::pair{0.5f, glm::vec3(1, 3, 0)}, std::pair{1.0f, glm::vec3(2, 3, 0)}}) {
      session.seek(time);
      EXPECT_NEAR(glm::distance(worldPlace(session, lamp), world), 0.0f, 1e-4f) << step << " at " << time;
    }
  };
  expectLamp("in the world");
  // put in the rig, which moves, at a time that is neither key's
  session.seek(0.25f);
  session.setParent({lamp}, rig);
  ASSERT_EQ(session.document().scene->find(lamp)->parent, rig);
  expectLamp("in the rig");
  // out to the world again; grouped, then ungrouped
  session.setParent({lamp}, fv::doc::kNoParent);
  expectLamp("out of the rig");
  const uint32_t own = session.addGroup({lamp});
  ASSERT_EQ(session.document().scene->find(lamp)->parent, own);
  expectLamp("grouped");
  session.ungroup(own);
  ASSERT_EQ(session.document().scene->find(lamp)->parent, fv::doc::kNoParent);
  expectLamp("ungrouped");
  // into a group standing aside and turned, by way of the rig
  const uint32_t       group = session.addGroup({});
  fv::scene::Transform aside = session.document().scene->find(group)->placement;
  aside.translation += glm::vec3(0.5f, 1, -2);
  aside.setRotation(glm::angleAxis(0.7f, glm::vec3(0, 1, 0)));
  session.setPlacement(group, aside);
  session.setParent({lamp}, rig);
  session.setParent({lamp}, group);
  ASSERT_EQ(session.document().scene->find(lamp)->parent, group);
  expectLamp("in a group aside");
  // put in the rig that is then removed: in the world where its keys stood it
  session.setParent({lamp}, rig);
  session.removeProps({rig});
  ASSERT_EQ(session.document().scene->find(lamp)->parent, fv::doc::kNoParent);
  expectLamp("its rig removed");
  // undone: back in the rig, its keys as they were there
  session.undo();
  ASSERT_EQ(session.document().scene->find(lamp)->parent, rig);
  expectLamp("the removal undone");
}
