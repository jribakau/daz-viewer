#include "engine/session/session.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <mutex>

using fv::scene::Stage;
using fv::session::Display;
using fv::session::Session;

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
  /// Runs the next job posted, waiting for one up to `timeout`; false when none came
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

// The viewport, as the session sees it: what it was sent, and the scenes it was asked to build
struct FakeDisplay : Display {
  struct Asked {
    std::shared_ptr<const fv::scene::RenderScene> scene;
    fv::scene::Bounds                             bounds;
    std::function<void(Built)>                    done;
  };
  std::vector<Stage>              stages;
  std::vector<fv::scene::Framing> framings;
  std::vector<Asked>              scenes;
  struct Lit {
    std::shared_ptr<const fv::scene::EnvironmentImage> image;
    std::function<void(std::string)>                   done;
  };
  std::vector<Lit> images;

  void setStage(const Stage& stage) override { stages.push_back(stage); }
  void setFraming(const fv::scene::Framing& framing) override { framings.push_back(framing); }
  void setScene(std::shared_ptr<const fv::scene::RenderScene> scene, const fv::scene::Bounds& bounds, std::function<void(Built)> done) override {
    scenes.push_back({std::move(scene), bounds, std::move(done)});
  }
  void setEnvironmentImage(std::shared_ptr<const fv::scene::EnvironmentImage> image, std::function<void(std::string)> done) override {
    images.push_back({std::move(image), std::move(done)});
  }
};

std::filesystem::path folder() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_session";
  std::filesystem::create_directories(path);
  return path;
}

std::filesystem::path writeText(const std::string& name, const std::string& text) {
  std::ofstream(folder() / name, std::ios::binary) << text;
  return folder() / name;
}

// One triangle, 2 m tall, standing on the floor at x 0 to 1
std::filesystem::path writeTriangle() {
  const float positions[] = {0, 0, 0, 1, 0, 0, 0, 2, 0};
  std::ofstream(folder() / "triangle.bin", std::ios::binary).write(reinterpret_cast<const char*>(positions), sizeof(positions));
  return writeText("triangle.gltf", R"({"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}], "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
  "buffers": [{"uri": "triangle.bin", "byteLength": 36}], "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 2, 0]}]})");
}

// A 2 x 1 Radiance HDR: a white texel and a half-grey one, flat RGBE as a narrow image is kept
std::filesystem::path writeSky() {
  return writeText("sky.hdr", std::string("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n") + "\x80\x80\x80\x81" + "\x80\x80\x80\x80");
}

// A scene file with the port test's view and an exposure
std::filesystem::path writePortView() {
  return writeText("view.fvscene", R"({"version": 3,
  "view": {"free": {"position": [-0.09638, 0.84045, 5.37753], "target": [1e-05, 0.80744, 0.01634], "lens": {"focalLength": 85}}},
  "raster": {"exposure": 0.65}})");
}

// Opens the triangle and has the display build it: the session then knows it is drawn
void openAndBuild(Session& session, FakeDisplay& display, UiQueue& ui) {
  session.open(writeTriangle());
  ASSERT_TRUE(ui.runNext());  // imported: the document's prop
  ASSERT_TRUE(ui.runNext());  // posed and placed: the display is asked to build it
  ASSERT_FALSE(display.scenes.empty());
  display.scenes.back().done({.triangles = 1, .parts = 1, .blases = 1, .instances = 1});
  ASSERT_TRUE(ui.runNext());  // built and drawn
}

}  // namespace

TEST(Session, TheFirstFitWaitsForTheViewsSizeAndFramesTheEmptyStage) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  EXPECT_TRUE(display.stages.empty());  // no shape to fit yet
  session.setViewSize(1200.0f, 800.0f);
  ASSERT_EQ(display.stages.size(), 1u);
  EXPECT_NEAR(display.stages.back().view.target.y, 0.9f, 1e-5f);  // half a standing figure's height
  EXPECT_EQ(session.document().stage.view.eye, display.stages.back().view.eye);
}

TEST(Session, AnOpenedSceneIsNamedAndFramedOnceItIsDrawn) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setViewSize(1200.0f, 800.0f);

  session.open(writeTriangle());
  EXPECT_TRUE(session.sceneInfo().loading);
  EXPECT_EQ(session.sceneInfo().loadingName, "triangle.gltf");
  ASSERT_TRUE(ui.runNext());
  EXPECT_TRUE(display.scenes.empty());  // in the document, on its way to the display
  ASSERT_TRUE(ui.runNext());
  ASSERT_EQ(display.scenes.size(), 1u);
  EXPECT_EQ(display.scenes[0].scene->placedTriangleCount(), 1u);
  EXPECT_FLOAT_EQ(display.scenes[0].bounds.max.y, 2.0f);
  EXPECT_TRUE(session.sceneInfo().name.empty());  // not drawn yet

  display.scenes[0].done({.triangles = 1, .parts = 1, .blases = 1, .instances = 1});
  ASSERT_TRUE(ui.runNext());
  EXPECT_FALSE(session.sceneInfo().loading);
  EXPECT_EQ(session.sceneInfo().name, "triangle.gltf");
  EXPECT_EQ(session.sceneInfo().triangles, 1u);
  EXPECT_NEAR(glm::distance(display.stages.back().view.target, glm::vec3(0.5f, 1.0f, 0.0f)), 0.0f, 1e-5f);
}

TEST(Session, ASceneFileSetsTheViewAndTheLookAndASceneOpenedAfterKeepsThatView) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setViewSize(1200.0f, 800.0f);

  session.open(writePortView());
  ASSERT_TRUE(ui.runNext());
  const Stage& stage = session.document().stage;
  EXPECT_NEAR(glm::distance(stage.view.eye, glm::vec3(-0.09638f, 0.84045f, 5.37753f)), 0.0f, 1e-5f);
  EXPECT_FLOAT_EQ(stage.view.lens.focalLengthMm, 85.0f);
  EXPECT_FLOAT_EQ(stage.look.exposure, 0.65f);
  EXPECT_EQ(display.stages.back().view.eye, stage.view.eye);

  const glm::vec3 eye = stage.view.eye;
  openAndBuild(session, display, ui);
  EXPECT_EQ(session.document().stage.view.eye, eye);  // not framed: the file's view holds
  // framing on purpose moves it, and the scene after that is framed again
  session.frameScene();
  EXPECT_NE(session.document().stage.view.eye, eye);
}

TEST(Session, WhatASceneFileDoesntGiveStaysAsItWas) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.open(writePortView());
  ASSERT_TRUE(ui.runNext());
  session.open(writeText("ground.fvscene", R"({"version": 3, "raster": {"ground": "off"}})"));
  ASSERT_TRUE(ui.runNext());
  const Stage& stage = session.document().stage;
  EXPECT_EQ(stage.surroundings.ground.mode, fv::scene::Ground::Mode::Off);
  EXPECT_FLOAT_EQ(stage.look.exposure, 0.65f);            // the first file's
  EXPECT_FLOAT_EQ(stage.view.lens.focalLengthMm, 85.0f);  // and its view
}

TEST(Session, TheLookAndTheSurroundingsAreTheDocumentsAndAreDrawn) {
  FakeDisplay     display;
  UiQueue         ui;
  Session         session(display, ui.poster());
  fv::scene::Look look;
  look.exposure = 2.0f;
  session.setLook(look);
  ASSERT_FALSE(display.stages.empty());
  EXPECT_EQ(display.stages.back().look.exposure, 2.0f);
  EXPECT_EQ(session.document().stage.look.exposure, 2.0f);

  fv::scene::Surroundings surroundings;
  surroundings.sun.intensity = 5.0f;
  surroundings.ground.mode   = fv::scene::Ground::Mode::Off;
  session.setSurroundings(surroundings);
  EXPECT_EQ(display.stages.back().surroundings, surroundings);
  EXPECT_EQ(session.document().stage.surroundings, surroundings);
  EXPECT_EQ(display.stages.back().look.exposure, 2.0f);  // the rest as it was
}

TEST(Session, AnotherLensLeavesTheCameraWhereItStands) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setViewSize(1200.0f, 800.0f);
  const fv::scene::CameraView before = session.document().stage.view;
  session.setLens({.focalLengthMm = 85.0f});
  const fv::scene::CameraView after = display.stages.back().view;
  EXPECT_EQ(after.lens.focalLengthMm, 85.0f);
  EXPECT_NEAR(glm::distance(after.eye, before.eye), 0.0f, 1e-5f);
  EXPECT_NEAR(glm::distance(after.target, before.target), 0.0f, 1e-5f);
  EXPECT_EQ(session.document().stage.view, after);
}

TEST(Session, AFileThatSetsTheStageTellsTheListenerAndTheSettersDont) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  int         told = 0;
  session.setStageListener([&] { ++told; });
  session.setLook({});
  session.setLens({});
  EXPECT_EQ(told, 0);  // what set them knows already
  session.open(writePortView());
  ASSERT_TRUE(ui.runNext());
  EXPECT_EQ(told, 1);
  EXPECT_EQ(session.document().stage.view.lens.focalLengthMm, 85.0f);
  EXPECT_FLOAT_EQ(session.document().stage.look.exposure, 0.65f);
}

TEST(Session, AFailedOpenIsReportedOnceAndTheSceneDrawnKeepsItsName) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndBuild(session, display, ui);

  session.open(folder() / "missing.glb");
  ASSERT_TRUE(ui.runNext());
  EXPECT_FALSE(session.sceneInfo().loading);
  EXPECT_EQ(session.sceneInfo().name, "triangle.gltf");
  EXPECT_EQ(session.takeErrors().size(), 1u);
  EXPECT_TRUE(session.takeErrors().empty());

  // and a scene the GPU couldn't take is reported the same way
  session.open(writeTriangle());
  ASSERT_TRUE(ui.runNext());
  ASSERT_TRUE(ui.runNext());
  display.scenes.back().done({.error = "out of memory"});
  ASSERT_TRUE(ui.runNext());
  EXPECT_FALSE(session.sceneInfo().loading);
  const std::vector<std::string> errors = session.takeErrors();
  ASSERT_EQ(errors.size(), 1u);
  EXPECT_EQ(errors[0], "triangle.gltf: out of memory");
}

TEST(Session, CameraMovesReachTheDocumentAndTheDisplay) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setViewSize(1200.0f, 800.0f);
  const glm::vec3 eye = session.document().stage.view.eye;
  session.orbit(50.0f, 10.0f);
  EXPECT_NE(session.document().stage.view.eye, eye);
  EXPECT_EQ(display.stages.back().view.eye, session.document().stage.view.eye);
  const size_t sent = display.stages.size();
  session.pan(10.0f, 0.0f);
  session.dolly(1.0f);
  EXPECT_EQ(display.stages.size(), sent + 2);

  session.setFraming({.aspect = 1.0f});
  ASSERT_FALSE(display.framings.empty());
  EXPECT_FLOAT_EQ(display.framings.back().aspect, 1.0f);
}

TEST(Session, AnOpenedModelIsTheDocumentsOneProp) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  const auto  before = session.document().scene;
  EXPECT_TRUE(before->props.empty());

  openAndBuild(session, display, ui);
  const auto first = session.document().scene;
  ASSERT_EQ(first->props.size(), 1u);
  EXPECT_EQ(first->props[0].name, "triangle.gltf");
  EXPECT_EQ(first->props[0].source.filename(), "triangle.gltf");
  ASSERT_TRUE(first->props[0].model);
  EXPECT_EQ(first->props[0].model->placements.size(), 1u);
  EXPECT_TRUE(before->props.empty());  // a version is never changed: the edit made a new one

  openAndBuild(session, display, ui);  // in place of the first
  const auto second = session.document().scene;
  ASSERT_EQ(second->props.size(), 1u);
  EXPECT_NE(second->props[0].id, first->props[0].id);
  EXPECT_EQ(first->props.size(), 1u);
}

TEST(Session, AVersionOvertakenOnItsWayIsntDrawn) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.open(writeTriangle());
  session.open(writeTriangle());
  ASSERT_TRUE(ui.runNext());  // the first imported: its version goes to be posed
  ASSERT_TRUE(ui.runNext());  // the second imported: a newer version goes after it
  ASSERT_TRUE(ui.runNext());  // the first posed: overtaken, dropped
  EXPECT_TRUE(display.scenes.empty());
  ASSERT_TRUE(ui.runNext());  // the second posed: drawn
  ASSERT_EQ(display.scenes.size(), 1u);
  EXPECT_TRUE(session.sceneInfo().loading);  // until the display has drawn it
  display.scenes[0].done({.triangles = 1});
  ASSERT_TRUE(ui.runNext());
  EXPECT_FALSE(session.sceneInfo().loading);
}

TEST(Session, AnEnvironmentImageLightsTheSceneOnceTheDisplayDrawsIt) {
  using Source = fv::scene::Environment::Source;
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  int         heard = 0;
  session.setStageListener([&] { ++heard; });

  fv::scene::Surroundings wanted;
  wanted.environment.source = Source::Image;
  wanted.environment.image  = writeSky();
  wanted.sun.intensity      = 5.0f;
  session.setSurroundings(wanted);
  // the rest at once; the environment as it was until its image is drawn
  EXPECT_EQ(session.document().stage.surroundings.sun.intensity, 5.0f);
  EXPECT_EQ(session.document().stage.surroundings.environment.source, Source::Studio);
  EXPECT_TRUE(session.document().stage.surroundings.environment.image.empty());
  EXPECT_TRUE(session.sceneInfo().loading);

  ASSERT_TRUE(ui.runNext());  // read: the display is asked to light with it
  ASSERT_EQ(display.images.size(), 1u);
  EXPECT_EQ(display.images[0].image->width, 2u);
  EXPECT_FLOAT_EQ(display.images[0].image->pixels[0].x, 1.0f);
  EXPECT_FLOAT_EQ(display.images[0].image->pixels[1].x, 0.5f);
  EXPECT_EQ(session.document().stage.surroundings.environment.source, Source::Studio);

  display.images[0].done({});
  ASSERT_TRUE(ui.runNext());  // drawn
  EXPECT_EQ(session.document().stage.surroundings.environment.source, Source::Image);
  EXPECT_EQ(session.document().stage.surroundings.environment.image, wanted.environment.image);
  EXPECT_EQ(display.stages.back().surroundings.environment.source, Source::Image);
  EXPECT_FALSE(session.sceneInfo().loading);
  EXPECT_EQ(heard, 1);

  // the studio again, and back: the display has the image already
  wanted.environment.source = Source::Studio;
  session.setSurroundings(wanted);
  wanted.environment.source = Source::Image;
  session.setSurroundings(wanted);
  EXPECT_EQ(session.document().stage.surroundings.environment.source, Source::Image);
  EXPECT_EQ(display.images.size(), 1u);
}

TEST(Session, AnEnvironmentImageThatCantBeReadLeavesTheLightAsItWas) {
  using Source = fv::scene::Environment::Source;
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());

  fv::scene::Surroundings wanted;
  wanted.environment.source = Source::Image;
  wanted.environment.image  = writeText("not a sky.hdr", "just words");
  session.setSurroundings(wanted);
  ASSERT_TRUE(ui.runNext());
  EXPECT_TRUE(display.images.empty());
  const std::vector<std::string> errors = session.takeErrors();
  ASSERT_EQ(errors.size(), 1u);
  EXPECT_NE(errors[0].find("not a sky.hdr"), std::string::npos) << errors[0];
  EXPECT_EQ(session.document().stage.surroundings.environment.source, Source::Studio);
  EXPECT_FALSE(session.sceneInfo().loading);
}

TEST(Session, AScenesModelsAreItsPropsWhereItPutsThem) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndBuild(session, display, ui);  // a scene there before
  const std::string triangle = writeTriangle().generic_string();
  session.open(writeText("props.fvscene", R"({"version": 3, "props": [
    {"id": "p:1", "kind": "group", "name": "Group", "parent": null, "visible": true, "transform": {"t": [1, 0, 0], "r": [0, 0, 0, 1], "s": [1, 1, 1]}},
    {"id": "p:2", "kind": "model", "name": "triangle", "parent": "p:1", "visible": true,
     "transform": {"t": [0, 0, 2], "r": [0, 0, 0, 1], "s": [1, 1, 1]}, "source": {"path": ")"
                                              + triangle + R"(", "rel": null, "format": "gltf"},
     "model": {"materials": {"default": {"edits": {"color": "#0000ff", "roughness": 0.25}}}}},
    {"id": "p:3", "kind": "model", "name": "hidden", "parent": null, "visible": false, "source": {"path": ")"
                                              + triangle + R"(", "rel": null, "format": "gltf"}},
    {"id": "p:4", "kind": "model", "name": "lost", "parent": null, "visible": true, "source": {"path": "F:/gone/lost.glb", "rel": null, "format": "glb"}},
    {"id": "p:5", "kind": "figure", "name": "Leyla 9", "parent": null, "visible": true, "source": {"path": null, "rel": "People/Genesis 9/Characters/Leyla 9.duf", "format": "duf"}},
    {"id": "p:6", "kind": "light", "name": "Lamp", "parent": "p:1", "visible": true, "light": {"type": "point", "intensity": 6}},
    {"id": "p:7", "kind": "light", "name": "Off", "parent": null, "visible": false, "light": {"type": "point", "intensity": 6}}]})"));
  EXPECT_TRUE(session.sceneInfo().loading);
  ASSERT_TRUE(ui.runNext());  // read, and its models imported

  const auto& props = session.document().scene->props;
  // the shown model found and the shown light: not the hidden ones, the lost one or the figure
  ASSERT_EQ(props.size(), 2u);
  EXPECT_EQ(props[0].name, "triangle");
  EXPECT_EQ(props[1].name, "Lamp");
  ASSERT_EQ(props[1].model->lights.size(), 1u);
  EXPECT_FLOAT_EQ(props[1].model->lights[0].light.intensity, 6.0f);
  EXPECT_EQ(glm::vec3(props[1].toWorld[3]), glm::vec3(1, 0, 0));
  EXPECT_NEAR(glm::distance(glm::vec3(props[0].toWorld[3]), glm::vec3(1, 0, 2)), 0.0f, 1e-5f);
  // its material as the file edits it (the importer's own for a mesh that names none)
  ASSERT_EQ(props[0].model->materials.size(), 1u);
  EXPECT_EQ(props[0].model->materials[0].baseColor, glm::vec4(0, 0, 1, 1));
  EXPECT_FLOAT_EQ(props[0].model->materials[0].roughness, 0.25f);
  // the lost model, and the figure with no content library to read it from
  const std::vector<std::string> errors = session.takeErrors();
  ASSERT_EQ(errors.size(), 2u);
  EXPECT_NE(errors[0].find("lost"), std::string::npos) << errors[0];
  EXPECT_NE(errors[1].find("content library"), std::string::npos) << errors[1];

  ASSERT_TRUE(ui.runNext());  // posed and placed: the display is asked to build it
  ASSERT_EQ(display.scenes.size(), 2u);
  EXPECT_NEAR(display.scenes.back().bounds.min.z, 2.0f, 1e-5f);
  ASSERT_EQ(display.scenes.back().scene->lights.size(), 1u);  // the lamp, where its group puts it
  EXPECT_EQ(display.scenes.back().scene->lights[0].position, glm::vec3(1, 0, 0));
}

TEST(Session, AnAddedDazAssetJoinsTheSceneBesideWhatIsThere) {
  // a content library of one prop: a triangle of a box's geometry, 10 cm on a side
  const std::filesystem::path library = folder() / "daz library";
  std::filesystem::create_directories(library / "data");
  std::filesystem::create_directories(library / "Props");
  std::ofstream(library / "data/box.dsf", std::ios::binary) << R"({"geometry_library": [{"id": "box", "type": "polygon_mesh",
      "vertices": {"count": 3, "values": [[10, 0, 0], [20, 0, 0], [10, 10, 0]]},
      "polygon_material_groups": {"count": 1, "values": ["Wood"]}, "polylist": {"count": 1, "values": [[0, 0, 0, 1, 2]]}}],
    "node_library": [{"id": "Box", "type": "node"}]})";
  std::ofstream(library / "Props/Box.duf", std::ios::binary) << R"({"asset_info": {"type": "prop"},
    "scene": {"nodes": [{"id": "Box-1", "url": "/data/box.dsf#Box", "geometries": [{"id": "box-1", "url": "/data/box.dsf#box"}]}]}})";

  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({library});
  session.setViewSize(800, 600);
  openAndBuild(session, display, ui);
  const auto                  before = session.document().scene;
  const fv::scene::CameraView view   = session.document().stage.view;

  session.addDazAsset("Props/Box.duf");
  EXPECT_TRUE(session.sceneInfo().loading);
  ASSERT_TRUE(ui.runNext());  // read: a new version, the triangle and the box after it
  const auto after = session.document().scene;
  ASSERT_EQ(after->props.size(), 2u);
  EXPECT_EQ(after->props[0].id, before->props[0].id);
  EXPECT_EQ(after->props[0].model, before->props[0].model);  // shared, not copied
  EXPECT_EQ(after->props[1].name, "Box");
  EXPECT_NE(after->props[1].id, before->props[0].id);
  EXPECT_EQ(after->props[1].toWorld, glm::mat4(1.0f));  // at the origin
  EXPECT_EQ(before->props.size(), 1u);                  // the version before stays as it was
  ASSERT_TRUE(ui.runNext());                            // posed and placed: the display is asked to build it
  ASSERT_EQ(display.scenes.size(), 2u);
  EXPECT_EQ(display.scenes.back().scene->parts.size(), 2u);
  display.scenes.back().done({.triangles = 2, .parts = 2});
  ASSERT_TRUE(ui.runNext());
  EXPECT_FALSE(session.sceneInfo().loading);
  EXPECT_EQ(session.document().stage.view, view);  // added to a scene: its view stays
  EXPECT_TRUE(session.takeErrors().empty());

  // one that isn't in the library is said, and the scene stays
  session.addDazAsset("Props/Missing.duf");
  ASSERT_TRUE(ui.runNext());
  const std::vector<std::string> errors = session.takeErrors();
  ASSERT_EQ(errors.size(), 1u);
  EXPECT_NE(errors[0].find("Missing"), std::string::npos) << errors[0];
  EXPECT_EQ(session.document().scene, after);
  EXPECT_FALSE(session.sceneInfo().loading);

  // added to an empty scene, it is framed once it is drawn
  FakeDisplay emptyDisplay;
  Session     empty(emptyDisplay, ui.poster());
  empty.setContentLibrary({library});
  empty.setViewSize(800, 600);
  const fv::scene::CameraView stage = empty.document().stage.view;
  empty.addDazAsset("Props/Box.duf");
  ASSERT_TRUE(ui.runNext());
  ASSERT_TRUE(ui.runNext());
  ASSERT_EQ(emptyDisplay.scenes.size(), 1u);
  emptyDisplay.scenes[0].done({.triangles = 1, .parts = 1});
  ASSERT_TRUE(ui.runNext());
  EXPECT_NE(empty.document().stage.view, stage);

  // and without a library, none is read
  Session lonely(display, ui.poster());
  lonely.addDazAsset("Props/Box.duf");
  ASSERT_EQ(lonely.takeErrors().size(), 1u);
  EXPECT_TRUE(lonely.document().scene->props.empty());
}
