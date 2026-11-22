#include "engine/session/session.hpp"

#include <gtest/gtest.h>

#include "engine/daz/editable.hpp"
#include "engine/io/scene_file.hpp"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <format>
#include <fstream>
#include <mutex>
#include <sstream>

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
  /// Waits, up to `timeout`, until `count` jobs are posted and not run; false when they don't come
  bool waitForJobs(size_t count, std::chrono::milliseconds timeout = 10s) {
    std::unique_lock lock(m_mutex);
    return m_posted.wait_for(lock, timeout, [&] { return m_jobs.size() >= count; });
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
  EXPECT_EQ(session.sceneInfo().name, "triangle.gltf");
}

TEST(Session, ABuildThatLetTheSceneDrawnGoAndFailedLeavesTheStageEmpty) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setViewSize(1200.0f, 800.0f);
  openAndBuild(session, display, ui);
  // the triangle's bounds framed: 2 m tall, standing on the floor
  session.frameScene();
  const glm::vec3 triangleTarget = session.document().stage.view.target;

  const uint32_t id = session.document().scene->props[0].id;
  session.setShown(id, false);
  ASSERT_TRUE(ui.runNext());  // posed and placed: the display is asked to build it
  display.scenes.back().done({.error = "the GPU hasn't the memory for it", .dropped = true});
  ASSERT_TRUE(ui.runNext());
  const std::vector<std::string> errors = session.takeErrors();
  ASSERT_EQ(errors.size(), 1u);
  EXPECT_NE(errors[0].find("let go"), std::string::npos) << errors[0];
  EXPECT_TRUE(session.sceneInfo().name.empty());
  EXPECT_EQ(session.sceneInfo().triangles, 0u);
  // and a fit frames the empty stage, not the triangle that is gone
  session.frameScene();
  EXPECT_NE(session.document().stage.view.target, triangleTarget);
  EXPECT_NEAR(session.document().stage.view.target.y, 0.9f, 1e-5f);  // half a standing figure's height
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

TEST(Session, AFileOpenedWhileAnotherLoadsStopsIt) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.open(writeTriangle());
  session.open(writeTriangle());
  ASSERT_TRUE(ui.runNext());  // the first: stopped by the second's open, dropped
  EXPECT_TRUE(session.document().scene->props.empty());
  EXPECT_TRUE(session.sceneInfo().loading);  // the second on its way
  ASSERT_TRUE(ui.runNext());                 // the second imported: its version goes to be posed
  ASSERT_EQ(session.document().scene->props.size(), 1u);
  ASSERT_TRUE(ui.runNext());  // posed: drawn
  ASSERT_EQ(display.scenes.size(), 1u);
  EXPECT_TRUE(session.takeErrors().empty());  // a stop isn't a failure
  EXPECT_TRUE(session.sceneInfo().loading);   // until the display has drawn it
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

TEST(Session, AStudioPickedWhileAnImageLoadsStaysWhenTheImageLands) {
  using Source = fv::scene::Environment::Source;
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());

  fv::scene::Surroundings wanted;
  wanted.environment.source = Source::Image;
  wanted.environment.image  = writeSky();
  session.setSurroundings(wanted);
  // the studio picked before the image is drawn: at once, and the image isn't read again
  wanted.environment.source = Source::Studio;
  session.setSurroundings(wanted);
  EXPECT_EQ(session.document().stage.surroundings.environment.source, Source::Studio);

  ASSERT_TRUE(ui.runNext());  // read
  ASSERT_EQ(display.images.size(), 1u);
  display.images[0].done({});
  ASSERT_TRUE(ui.runNext());  // drawn: the display has it, but the studio stays the source
  EXPECT_EQ(session.document().stage.surroundings.environment.source, Source::Studio);
  EXPECT_EQ(session.document().stage.surroundings.environment.image, wanted.environment.image);
  EXPECT_FALSE(session.sceneInfo().loading);

  // the image asked for again: it is drawn already, so it is the source at once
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

  const fv::doc::Scene& scene = *session.document().scene;
  const auto&           props = scene.props;
  // every prop it lists, as it lists them; drawn where it could be read and is shown
  ASSERT_EQ(props.size(), 7u);
  const std::vector<std::string> names = {"Group", "triangle", "hidden", "lost", "Leyla 9", "Lamp", "Off"};
  for(size_t i = 0; i < names.size(); ++i) {
    EXPECT_EQ(props[i].name, names[i]);
    EXPECT_EQ(props[i].fileId, std::format("p:{}", i + 1));
  }
  EXPECT_EQ(props[0].kind, fv::doc::Prop::Kind::Group);
  EXPECT_EQ(props[4].kind, fv::doc::Prop::Kind::Daz);
  EXPECT_EQ(props[4].kindName, "figure");
  EXPECT_EQ(props[1].parent, props[0].id);
  EXPECT_EQ(props[5].parent, props[0].id);
  EXPECT_EQ(props[2].parent, fv::doc::kNoParent);
  for(const size_t unread : {0, 2, 3, 4})  // a group, one hidden, one lost, a figure with no library
    EXPECT_FALSE(props[unread].model) << props[unread].name;
  EXPECT_FALSE(props[2].shown);
  ASSERT_TRUE(props[1].model);
  ASSERT_TRUE(props[6].model);  // a hidden light is made all the same: there is nothing to read
  ASSERT_EQ(props[5].model->lights.size(), 1u);
  EXPECT_FLOAT_EQ(props[5].model->lights[0].light.intensity, 6.0f);
  EXPECT_EQ(glm::vec3(fv::doc::toWorld(scene, props[5])[3]), glm::vec3(1, 0, 0));
  EXPECT_NEAR(glm::distance(glm::vec3(fv::doc::toWorld(scene, props[1])[3]), glm::vec3(1, 0, 2)), 0.0f, 1e-5f);
  EXPECT_EQ(props[1].placement.translation, glm::vec3(0, 0, 2));  // in its parent
  // its material as the file edits it (the importer's own for a mesh that names none), over the
  // model's own, which stays as it was read
  const auto drawn = fv::doc::materialsOf(props[1]);
  ASSERT_EQ(drawn.size(), 1u);
  EXPECT_EQ(drawn[0].baseColor, glm::vec4(0, 0, 1, 1));
  EXPECT_FLOAT_EQ(drawn[0].roughness, 0.25f);
  EXPECT_NE(props[1].model->materials[0].baseColor, glm::vec4(0, 0, 1, 1));
  EXPECT_EQ(fv::doc::editsOf(props[1], 0).number(fv::scene::edit::kRoughness), 0.25f);
  // the lost model, and the figure with no content library to read it from
  const std::vector<std::string> errors = session.takeErrors();
  ASSERT_EQ(errors.size(), 2u);
  EXPECT_NE(errors[0].find("lost"), std::string::npos) << errors[0];
  EXPECT_NE(errors[1].find("content library"), std::string::npos) << errors[1];
  EXPECT_EQ(session.scenePath().filename(), "props.fvscene");
  EXPECT_FALSE(session.modified());
  EXPECT_FALSE(session.history().canUndo());

  ASSERT_TRUE(ui.runNext());  // posed and placed: the display is asked to build it
  ASSERT_EQ(display.scenes.size(), 2u);
  EXPECT_NEAR(display.scenes.back().bounds.min.z, 2.0f, 1e-5f);
  ASSERT_EQ(display.scenes.back().scene->lights.size(), 1u);  // the lamp, where its group puts it
  EXPECT_EQ(display.scenes.back().scene->lights[0].position, glm::vec3(1, 0, 0));
}

namespace {

// The display's next scene: posed and placed, then built and drawn
void drawNext(FakeDisplay& display, UiQueue& ui) {
  const size_t asked = display.scenes.size();
  ASSERT_TRUE(ui.runNext());  // posed and placed: the display is asked to build it
  ASSERT_EQ(display.scenes.size(), asked + 1);
  display.scenes.back().done({.triangles = display.scenes.back().scene->placedTriangleCount()});
  ASSERT_TRUE(ui.runNext());  // built and drawn
}

// A scene file of the triangle twice, the second hidden, a lamp, and what this app doesn't read
std::filesystem::path writeTwoTriangles() {
  const std::string triangle = writeTriangle().generic_string();
  return writeText("two.fvscene", R"({"version": 3, "app": "Figure Viewer", "future": {"kept": [1, 2]},
  "props": [
    {"id": "p:1", "kind": "model", "name": "shown", "parent": null, "visible": true, "offCamera": true,
     "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "e": [0, 0, 0], "s": [1, 1, 1]},
     "source": {"path": ")" + triangle + R"(", "rel": null, "format": "gltf"}, "nodes": {"3": {"visible": false}}},
    {"id": "p:2", "kind": "model", "name": "hidden", "parent": null, "visible": false,
     "transform": {"t": [5, 0, 0], "r": [0, 0, 0, 1], "e": [0, 0, 0], "s": [1, 1, 1]},
     "source": {"path": ")" + triangle + R"(", "rel": null, "format": "gltf"}},
    {"id": "p:3", "kind": "light", "name": "Lamp", "parent": null, "visible": true, "light": {"type": "spot", "intensity": 6, "group": 2}}],
  "raster": {"toneMap": "agx", "exposure": 0.5}, "lighting": {"envSource": "sky", "sunTime": 20.5}})");
}

// Opens `path`, a scene file of models and lights, and draws it
void openSceneAndBuild(Session& session, FakeDisplay& display, UiQueue& ui, const std::filesystem::path& path) {
  session.open(path);
  ASSERT_TRUE(ui.runNext());  // read, its models imported: the document's
  drawNext(display, ui);
}

std::string readText(const std::filesystem::path& path) {
  std::ifstream     in(path, std::ios::binary);
  std::stringstream text;
  text << in.rdbuf();
  return text.str();
}

}  // namespace

TEST(Session, AnEditIsAnUndoStepAndTheStageIsnt) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setViewSize(1200.0f, 800.0f);
  openAndBuild(session, display, ui);
  const auto      opened = session.document().scene;
  const uint32_t  id     = opened->props[0].id;
  const glm::vec3 eye    = session.document().stage.view.eye;
  EXPECT_FALSE(session.history().canUndo());

  fv::scene::Transform moved = opened->props[0].placement;
  moved.translation          = {0, 0, 3};
  session.setPlacement(id, moved);
  const auto edited = session.document().scene;
  EXPECT_NE(edited, opened);
  EXPECT_EQ(opened->props[0].placement.translation, glm::vec3(0.0f));  // the version before as it was
  EXPECT_EQ(edited->props[0].model, opened->props[0].model);           // its model shared
  EXPECT_EQ(session.history().undoLabel(), "Place triangle.gltf");
  drawNext(display, ui);
  EXPECT_NEAR(display.scenes.back().bounds.min.z, 3.0f, 1e-5f);
  EXPECT_EQ(session.document().stage.view.eye, eye);  // an edit isn't framed

  fv::scene::Look look;
  look.exposure = 2.0f;
  session.setLook(look);  // not a step
  EXPECT_EQ(session.history().undoLabel(), "Place triangle.gltf");

  session.undo();
  EXPECT_EQ(session.document().scene, opened);
  EXPECT_EQ(session.document().stage.look.exposure, 2.0f);  // the stage stays
  EXPECT_EQ(session.history().redoLabel(), "Place triangle.gltf");
  drawNext(display, ui);
  EXPECT_NEAR(display.scenes.back().bounds.min.z, 0.0f, 1e-5f);
  session.redo();
  EXPECT_EQ(session.document().scene, edited);
  EXPECT_FALSE(session.history().canRedo());

  // the same again changes nothing, and an unknown prop is no edit
  session.setPlacement(id, moved);
  session.setShown(id + 100, false);
  EXPECT_EQ(session.document().scene, edited);
}

TEST(Session, EditsMadeWhileOneIsOnItsWayGoAfterItTheNewestOnly) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndBuild(session, display, ui);
  const uint32_t id = session.document().scene->props[0].id;

  fv::scene::Transform placement;
  placement.translation = {0, 0, 1};
  session.setPlacement(id, placement);
  ASSERT_TRUE(ui.runNext());  // posed: on its way to the display
  ASSERT_EQ(display.scenes.size(), 2u);
  for(const float z : {2.0f, 3.0f}) {  // made while it is
    placement.translation.z = z;
    session.setPlacement(id, placement);
  }
  EXPECT_FALSE(ui.runNext(std::chrono::milliseconds(100)));  // nothing more goes until it is drawn
  EXPECT_TRUE(session.sceneInfo().loading);
  display.scenes.back().done({.triangles = 1});
  ASSERT_TRUE(ui.runNext());  // drawn: the newest goes
  drawNext(display, ui);
  ASSERT_EQ(display.scenes.size(), 3u);
  EXPECT_NEAR(display.scenes.back().bounds.min.z, 3.0f, 1e-5f);
  EXPECT_FALSE(session.sceneInfo().loading);

  // an edit undone before it is drawn leaves the display with what it has
  session.setShown(id, false);
  session.undo();
  ASSERT_TRUE(ui.runNext());  // the hidden version, posed: overtaken by the undo
  EXPECT_FALSE(ui.runNext(std::chrono::milliseconds(100)));
  EXPECT_EQ(display.scenes.size(), 3u);
  EXPECT_FALSE(session.sceneInfo().loading);
}

TEST(Session, AHiddenPropIsReadOnceItIsShownIntoEveryVersionThatHasIt) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openSceneAndBuild(session, display, ui, writeTwoTriangles());
  const auto opened = session.document().scene;
  ASSERT_EQ(opened->props.size(), 3u);
  const fv::doc::Prop& hidden = opened->props[1];
  EXPECT_FALSE(hidden.model);  // not read while hidden
  EXPECT_EQ(display.scenes.back().scene->placedTriangleCount(), 1u);

  session.setShown(hidden.id, true);
  EXPECT_TRUE(session.reading(hidden.id));
  EXPECT_EQ(session.history().undoLabel(), "Show hidden");
  ASSERT_TRUE(ui.runNext());  // read: into the document's version
  EXPECT_FALSE(session.reading(hidden.id));
  ASSERT_TRUE(session.document().scene->props[1].model);
  drawNext(display, ui);  // the version shown but not read draws as the one drawn: nothing was flattened for it
  EXPECT_EQ(display.scenes.back().scene->placedTriangleCount(), 2u);
  EXPECT_NEAR(display.scenes.back().bounds.max.x, 6.0f, 1e-5f);
  EXPECT_TRUE(session.takeErrors().empty());

  // the version before has it too, hidden, and still counts as the one opened
  session.undo();
  EXPECT_FALSE(session.document().scene->props[1].shown);
  EXPECT_TRUE(session.document().scene->props[1].model);
  EXPECT_FALSE(session.modified());
}

TEST(Session, ItIsModifiedByEditsAndTheStageButNotByTheCamera) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  int         heard = 0;
  session.setDocumentListener([&] { ++heard; });
  session.setLook({.exposure = 2.0f});
  EXPECT_FALSE(session.modified());  // nothing in it to save

  openAndBuild(session, display, ui);
  EXPECT_GT(heard, 0);
  EXPECT_FALSE(session.modified());
  EXPECT_EQ(session.documentName(), "triangle.gltf");
  EXPECT_TRUE(session.scenePath().empty());  // a glTF: a save asks where
  session.setViewSize(1200.0f, 800.0f);
  session.orbit(40.0f, 0.0f);
  EXPECT_FALSE(session.modified());

  const uint32_t id = session.document().scene->props[0].id;
  heard             = 0;
  session.setShown(id, false);
  EXPECT_TRUE(session.modified());
  EXPECT_EQ(heard, 1);
  session.undo();
  EXPECT_FALSE(session.modified());  // back to the version opened
  ASSERT_TRUE(ui.runNext());         // the hidden version, posed: overtaken
  session.setLens({.focalLengthMm = 85.0f});
  EXPECT_TRUE(session.modified());

  session.setSelected(id);
  EXPECT_EQ(session.selected(), id);
  openAndBuild(session, display, ui);  // another document
  EXPECT_EQ(session.selected(), fv::doc::kNoParent);
  EXPECT_FALSE(session.modified());
  EXPECT_FALSE(session.history().canRedo());
}

TEST(Session, AGltfIsSavedAsASceneFileOfOneModel) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setViewSize(1200.0f, 800.0f);
  openAndBuild(session, display, ui);
  const uint32_t       id = session.document().scene->props[0].id;
  fv::scene::Transform placement;
  placement.translation = {1, 0, -2};
  placement.setEuler({0, 30, 0});
  placement.scale = glm::vec3(2.0f);
  session.setPlacement(id, placement);
  drawNext(display, ui);
  session.setLook({.exposure = 0.25f});
  ASSERT_TRUE(session.modified());

  const std::filesystem::path path = folder() / "saved gltf.fvscene";
  std::filesystem::remove(path);
  ASSERT_EQ(session.save(path), "");
  EXPECT_FALSE(session.modified());
  EXPECT_EQ(session.scenePath(), path);
  EXPECT_EQ(session.documentName(), "saved gltf.fvscene");
  EXPECT_FALSE(std::filesystem::exists(folder() / "saved gltf.fvscene.saving"));

  const fv::io::SceneFile file = fv::io::readSceneFile(path);
  ASSERT_TRUE(file.ok()) << file.error;
  ASSERT_EQ(file.props.size(), 1u);
  const fv::io::SceneProp& prop = file.props[0];
  EXPECT_EQ(prop.kind, fv::io::SceneProp::Kind::Model);
  EXPECT_EQ(prop.name, "triangle.gltf");
  EXPECT_EQ(prop.file, writeTriangle());
  EXPECT_EQ(prop.transform.translation, placement.translation);
  EXPECT_EQ(prop.transform.eulerDeg, placement.eulerDeg);
  EXPECT_EQ(prop.transform.scale, placement.scale);
  ASSERT_TRUE(file.view);
  EXPECT_NEAR(glm::distance(file.view->eye, session.document().stage.view.eye), 0.0f, 1e-5f);
  fv::scene::Look look;
  file.look.applyTo(look);
  EXPECT_EQ(look, session.document().stage.look);

  // opened again, it is the document it was
  openSceneAndBuild(session, display, ui, path);
  ASSERT_EQ(session.document().scene->props.size(), 1u);
  EXPECT_EQ(session.document().scene->props[0].placement, prop.transform);
  EXPECT_FALSE(session.modified());
}

TEST(Session, ASavedSceneFileKeepsWhatTheAppDoesntReadAndWritesOnlyWhatChanged) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  const auto  original = writeTwoTriangles();
  const auto  before   = readText(original);
  openSceneAndBuild(session, display, ui, original);
  const fv::doc::Scene& scene = *session.document().scene;
  const uint32_t        lamp  = scene.props[2].id;
  fv::scene::Transform  moved = scene.props[0].placement;
  moved.translation           = {0, 1, 0};
  session.setPlacement(scene.props[0].id, moved);
  session.setShown(lamp, false);
  fv::scene::Surroundings light = session.document().stage.surroundings;
  light.sun.azimuthDeg          = 123.0f;
  session.setSurroundings(light);

  const std::filesystem::path path = folder() / "two saved.fvscene";
  ASSERT_EQ(session.save(path), "");
  const std::string text = readText(path);
  // what this app doesn't read, as it was
  for(const char* kept : {R"("future": {)", R"("offCamera": true)", R"("nodes": {)", R"("group": 2)", R"("sunTime": 20.5)"})
    EXPECT_NE(text.find(kept), std::string::npos) << kept;
  // and what it stood something in for: the file's tone map and sky, which weren't changed
  EXPECT_NE(text.find(R"("toneMap": "agx")"), std::string::npos);
  EXPECT_NE(text.find(R"("envSource": "sky")"), std::string::npos);
  EXPECT_NE(text.find(R"("sunAzimuth": 123)"), std::string::npos);
  EXPECT_NE(text.find(R"("exposure": 0.5)"), std::string::npos);

  const fv::io::SceneFile file = fv::io::readSceneFile(path);
  ASSERT_TRUE(file.ok()) << file.error;
  ASSERT_EQ(file.props.size(), 3u);
  EXPECT_EQ(file.props[0].transform.translation, glm::vec3(0, 1, 0));
  EXPECT_FALSE(file.props[1].visible);
  EXPECT_EQ(file.props[1].transform.translation, glm::vec3(5, 0, 0));
  EXPECT_FALSE(file.props[2].visible);
  EXPECT_EQ(file.props[2].id, "p:3");
  EXPECT_EQ(readText(original), before);  // the file opened as it was

  // saved again with nothing changed, it is the same file
  ASSERT_EQ(session.save(path), "");
  EXPECT_EQ(readText(path), text);
}

TEST(Session, TheDocumentsSubdivisionIsItsFilesElseTheLoadingsAndASaveWritesIt) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  // a file that doesn't say: the level figures are read at, written by a save as the old app wrote it
  openSceneAndBuild(session, display, ui, writeTwoTriangles());
  EXPECT_EQ(session.subdivision(), Session::Loading{}.subdivision);
  const std::filesystem::path unsaid = folder() / "subdivision unsaid.fvscene";
  ASSERT_EQ(session.save(unsaid), "");
  EXPECT_EQ(fv::io::readSceneFile(unsaid).subdivision, Session::Loading{}.subdivision);

  // one that says: its own, whatever figures are read at elsewhere
  std::string text = readText(writeTwoTriangles());
  text.replace(text.find(R"("app": "Figure Viewer",)"), std::string(R"("app": "Figure Viewer",)").size(),
               R"("app": "Figure Viewer", "subdivision": 2,)");
  openSceneAndBuild(session, display, ui, writeText("subdivision two.fvscene", text));
  EXPECT_EQ(session.subdivision(), 2);
  session.setLoading({.maxTextureSize = 1024, .subdivision = Session::Loading{}.subdivision});
  EXPECT_EQ(session.subdivision(), 2);  // the level wasn't changed: the file's holds
  EXPECT_EQ(session.loading().maxTextureSize, 1024u);
  // a level chosen takes over the file's, as the old app's Render tab did, and is saved
  session.setLoading({.subdivision = 0});
  EXPECT_EQ(session.subdivision(), 0);
  const std::filesystem::path chosen = folder() / "subdivision chosen.fvscene";
  ASSERT_EQ(session.save(chosen), "");
  EXPECT_EQ(fv::io::readSceneFile(chosen).subdivision, 0);
  EXPECT_EQ(session.subdivision(), 0);  // the file saved says it now
}

TEST(Session, ASaveThatFailsSaysWhyAndLeavesTheDocumentModified) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndBuild(session, display, ui);
  session.setShown(session.document().scene->props[0].id, false);
  const std::string error = session.save(folder() / "no such folder" / "scene.fvscene");
  EXPECT_NE(error.find("scene.fvscene"), std::string::npos) << error;
  EXPECT_TRUE(session.modified());
  EXPECT_TRUE(session.scenePath().empty());
}

namespace {
// A content library of a figure (a quad, a metre on a side, on the floor) with two dials: Lift raises a
// corner 10 cm, Wide pushes another out 10 cm; a character of it whose file sets Wide; and a shape
// preset that lifts it three quarters and scales it a tenth up
std::filesystem::path writeFigureLibrary() {
  // the test's own: tests run beside each other write their files apart
  const std::filesystem::path library = folder() / "daz figure" / testing::UnitTest::GetInstance()->current_test_info()->name();
  const auto put = [&](const std::string& file, const std::string& text) {
    std::filesystem::create_directories((library / file).parent_path());
    std::ofstream(library / file, std::ios::binary) << text;
  };
  put("data/fig/fig.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 4, "values": [[0, 0, 0], [100, 0, 0], [100, 0, 100], [0, 0, 100]]},
      "polygon_material_groups": {"count": 1, "values": ["Skin"]}, "polylist": {"count": 1, "values": [[0, 0, 0, 3, 2, 1]]}}],
    "node_library": [{"id": "Fig", "type": "figure"}]})");
  put("data/fig/Morphs/Test/Shapes/Lift.dsf", R"({"modifier_library": [{"id": "Lift", "name": "Lift", "parent": "#Fig",
      "channel": {"id": "value", "label": "Lift", "value": 0}, "morph": {"vertex_count": 4, "deltas": {"values": [[0, 0, 10, 0]]}}}]})");
  put("data/fig/Morphs/Test/Shapes/Wide.dsf", R"({"modifier_library": [{"id": "Wide", "name": "Wide", "parent": "#Fig",
      "channel": {"id": "value", "label": "Wide", "value": 0}, "morph": {"vertex_count": 4, "deltas": {"values": [[1, 10, 0, 0]]}}}]})");
  put("People/Fig.duf", R"({"asset_info": {"type": "figure"}, "scene": {
    "nodes": [{"id": "Fig", "url": "/data/fig/fig.dsf#Fig", "geometries": [{"id": "Fig-1", "url": "/data/fig/fig.dsf#body"}]}],
    "modifiers": [{"id": "Wide", "url": "/data/fig/Morphs/Test/Shapes/Wide.dsf#Wide", "channel": {"id": "value", "current_value": 1}}]}})");
  put("Presets/Lifted.duf", R"({"asset_info": {"type": "preset_shape"}, "scene": {"animations": [
    {"url": "name://@selection#Lift:?value", "keys": [[0, 0.75]]},
    {"url": "name://@selection:?scale/general/value", "keys": [[0, 1.1]]},
    {"url": "name://Hair#Longer:?value", "keys": [[0, 1]]}]}})");
  return library;
}

// Runs what the session hands back, the display building each scene it is asked for, until nothing
// is on its way
void settle(Session& session, FakeDisplay& display, UiQueue& ui) {
  for(int jobs = 0; jobs < 100; ++jobs) {
    for(FakeDisplay::Asked& asked : display.scenes)
      if(asked.done)
        std::exchange(asked.done, nullptr)({.triangles = asked.scene->placedTriangleCount()});
    if(!session.sceneInfo().loading)
      return;
    ASSERT_TRUE(ui.runNext());
  }
  FAIL() << "the session never settled";
}

// The dials figure `id` of the document is shaped at
fv::doc::DialValues dialsOf(const Session& session, uint32_t id) {
  const fv::doc::Prop* prop = session.document().scene->find(id);
  return prop && prop->shaping ? prop->shaping->dials : fv::doc::DialValues{};
}
}  // namespace

TEST(Session, AFiguresDialsReshapeItADragIsOneStepAndASaveKeepsThem) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  session.setContentLibrary({library});
  session.setViewSize(800, 600);
  session.addDazAsset("People/Fig.duf", "character");
  settle(session, display, ui);
  ASSERT_EQ(session.document().scene->props.size(), 1u);
  const fv::doc::Prop& added = session.document().scene->props[0];
  ASSERT_TRUE(added.figure);
  ASSERT_TRUE(added.shaping && added.shape);
  const uint32_t id     = added.id;
  const auto     before = session.document().scene;
  const size_t   asked  = display.scenes.size();

  // a new version at once, its model reshaped after: the version drawn stays until then
  session.setDials(id, {{"Lift", 0.5f}}, "Set Lift");
  EXPECT_EQ(dialsOf(session, id), (fv::doc::DialValues{{"Lift", 0.5f}}));
  EXPECT_EQ(session.document().scene->props[0].model, added.model);
  EXPECT_TRUE(session.sceneInfo().shaping);
  EXPECT_EQ(display.scenes.size(), asked);
  EXPECT_EQ(session.history().undoLabel(), "Set Lift");
  settle(session, display, ui);
  EXPECT_NE(session.document().scene->props[0].model, added.model);
  ASSERT_GT(display.scenes.size(), asked);
  EXPECT_NEAR(display.scenes.back().bounds.max.y, 0.05f, 1e-5f);
  const auto halfway = session.document().scene;

  // a drag: one step, drawn at its last value
  for(const float lift : {0.6f, 0.7f, 0.8f})
    session.setDials(id, {{"Lift", lift}}, "Set Lift", "dial Lift");
  settle(session, display, ui);
  EXPECT_NEAR(display.scenes.back().bounds.max.y, 0.08f, 1e-5f);
  session.undo();
  EXPECT_EQ(session.document().scene, halfway);
  settle(session, display, ui);
  EXPECT_NEAR(display.scenes.back().bounds.max.y, 0.05f, 1e-5f);
  session.undo();
  EXPECT_EQ(session.document().scene, before);
  EXPECT_EQ(session.history().undoLabel(), "Add Fig");
  settle(session, display, ui);
  EXPECT_NEAR(display.scenes.back().bounds.max.y, 0.0f, 1e-5f);
  session.redo();
  session.redo();
  EXPECT_EQ(dialsOf(session, id), (fv::doc::DialValues{{"Lift", 0.8f}}));
  settle(session, display, ui);

  // back to where its file stands it: no longer the user's; every dial back to its rest, the
  // character's own too
  session.setDials(id, {{"Lift", 0.0f}}, "Set Lift");
  EXPECT_TRUE(dialsOf(session, id).empty());
  session.setDials(id, {{"Lift", 0.25f}}, "Set Lift");
  session.resetDials(id);
  EXPECT_EQ(dialsOf(session, id), (fv::doc::DialValues{{"Wide", 0.0f}}));
  EXPECT_EQ(session.history().undoLabel(), "Reset the dials of Fig");
  session.setDials(id, {{"Lift", 0.25f}}, "Set Lift");
  settle(session, display, ui);

  // saved as the old app saved them, and read back
  const std::filesystem::path path = folder() / "dialled.fvscene";
  ASSERT_EQ(session.save(path), "");
  const fv::io::SceneFile file = fv::io::readSceneFile(path);
  ASSERT_TRUE(file.ok()) << file.error;
  ASSERT_EQ(file.props.size(), 1u);
  EXPECT_EQ(file.props[0].morphs, (std::vector<std::pair<std::string, float>>{{"Lift", 0.25f}, {"Wide", 0.0f}}));
  Session reopened(display, ui.poster());
  reopened.setContentLibrary({library});
  reopened.open(path);
  settle(reopened, display, ui);
  ASSERT_EQ(reopened.document().scene->props.size(), 1u);
  EXPECT_EQ(dialsOf(reopened, reopened.document().scene->props[0].id), (fv::doc::DialValues{{"Lift", 0.25f}, {"Wide", 0.0f}}));
  EXPECT_FALSE(reopened.modified());
}

TEST(Session, AShapePresetPutsItsDialsAndScaleOnTheSelectedFigure) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  session.setContentLibrary({library});
  session.addDazAsset("People/Fig.duf", "character");
  settle(session, display, ui);
  const uint32_t id = session.document().scene->props[0].id;
  session.applyShapePreset(id, "Presets/Lifted.duf");
  settle(session, display, ui);
  EXPECT_EQ(session.history().undoLabel(), "Put Lifted on Fig");
  EXPECT_EQ(dialsOf(session, id), (fv::doc::DialValues{{"Lift", 0.75f}}));
  const fv::doc::Prop& prop = session.document().scene->props[0];
  ASSERT_EQ(prop.shaping->pose.size(), 1u);
  EXPECT_EQ(prop.shaping->pose[0].bone, "Fig");
  EXPECT_EQ(prop.shaping->pose[0].axis, fv::daz::kGeneralAxis);
  EXPECT_FLOAT_EQ(prop.shaping->pose[0].value, 1.1f);
  // the lift, a tenth larger
  EXPECT_NEAR(display.scenes.back().bounds.max.y, 0.075f * 1.1f, 1e-5f);
  EXPECT_TRUE(session.takeErrors().empty());
  // said as the old app said it: what of it the figure hasn't was skipped
  const auto notices = session.takeNotices();
  ASSERT_EQ(notices.size(), 1u);
  EXPECT_EQ(notices[0].about, Session::Notice::About::ShapePreset);
  EXPECT_EQ(notices[0].text, "Applied Lifted. 1 of its controls aren't on this figure and were skipped.");
  // put on nothing, it says so
  session.applyShapePreset(id + 100, "Presets/Lifted.duf");
  EXPECT_EQ(session.takeErrors().size(), 1u);
}

TEST(Session, AShapePresetThatLandsDuringADragLeavesTheDragOneStep) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  session.setContentLibrary({library});
  session.addDazAsset("People/Fig.duf", "character");
  settle(session, display, ui);
  const uint32_t id = session.document().scene->props[0].id;
  session.takeNotices();
  using fv::doc::History;

  // a preset asked for, and a slider's drag begun before it lands, going on after it
  session.applyShapePreset(id, "Presets/Lifted.duf");
  session.setDials(id, {{"Wide", 0.5f}}, "Set Wide", "dial Wide #1", History::Merge::Gesture);
  while(session.takeNotices().empty())
    ASSERT_TRUE(ui.runNext());
  session.setDials(id, {{"Wide", 0.25f}}, "Set Wide", "dial Wide #1", History::Merge::Gesture);
  settle(session, display, ui);
  EXPECT_TRUE(session.takeErrors().empty());
  EXPECT_EQ(dialsOf(session, id), (fv::doc::DialValues{{"Lift", 0.75f}, {"Wide", 0.25f}}));

  // the drag is one step, undone whole with the preset kept; the preset is the step before it
  EXPECT_EQ(session.history().undoLabel(), "Set Wide");
  session.undo();
  EXPECT_EQ(dialsOf(session, id), (fv::doc::DialValues{{"Lift", 0.75f}}));
  EXPECT_EQ(session.document().scene->props[0].shaping->pose.size(), 1u);
  EXPECT_EQ(session.history().undoLabel(), "Put Lifted on Fig");
  settle(session, display, ui);
  EXPECT_NEAR(display.scenes.back().bounds.max.y, 0.075f * 1.1f, 1e-5f);  // reshaped as it is now
  session.undo();
  EXPECT_TRUE(dialsOf(session, id).empty());
  EXPECT_TRUE(session.document().scene->props[0].shaping->pose.empty());
  EXPECT_EQ(session.history().undoLabel(), "Add Fig");
  settle(session, display, ui);
  EXPECT_NEAR(display.scenes.back().bounds.max.y, 0.0f, 1e-5f);
}

TEST(Session, ASaveKeepsTheDialsAFigureHasntAndAShapePresetsPose) {
  const std::filesystem::path library = writeFigureLibrary();
  // the figure with a dial of a product this library hasn't
  const std::filesystem::path opened = writeText("unknown dial.fvscene", R"({"version": 3, "props": [
    {"id": "p:1", "kind": "character", "name": "Fig", "parent": null, "visible": true,
     "source": {"path": null, "rel": "People/Fig.duf", "format": "duf"},
     "figure": {"morphs": {"Lift": 0.5, "Gone": 0.3}}}]})");
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  session.setContentLibrary({library});
  session.open(opened);
  settle(session, display, ui);
  ASSERT_EQ(session.document().scene->props.size(), 1u);
  const uint32_t id = session.document().scene->props[0].id;
  // said, and kept as it came
  const auto notices = session.takeNotices();
  ASSERT_EQ(notices.size(), 1u);
  EXPECT_EQ(notices[0].text, "Fig: 1 morph dial not found");
  EXPECT_EQ(dialsOf(session, id), (fv::doc::DialValues{{"Gone", 0.3f}, {"Lift", 0.5f}}));
  // a reset leaves it, it being no dial of this figure's to reset
  session.resetDials(id);
  EXPECT_EQ(dialsOf(session, id), (fv::doc::DialValues{{"Gone", 0.3f}, {"Wide", 0.0f}}));
  session.undo();

  // a dial set, a preset's scale: both saved, the dial it hasn't too
  session.applyShapePreset(id, "Presets/Lifted.duf");
  settle(session, display, ui);
  const std::filesystem::path path = folder() / "unknown dial saved.fvscene";
  ASSERT_EQ(session.save(path), "");
  const fv::io::SceneFile file = fv::io::readSceneFile(path);
  ASSERT_TRUE(file.ok()) << file.error;
  EXPECT_EQ(file.props[0].morphs, (std::vector<std::pair<std::string, float>>{{"Gone", 0.3f}, {"Lift", 0.75f}}));
  using Pose = fv::io::SceneProp::PoseValue;
  ASSERT_EQ(file.props[0].pose.size(), 1u);
  EXPECT_EQ(file.props[0].pose[0], (Pose{"Fig", Pose::Kind::Scale, fv::io::SceneProp::kGeneralScaleAxis, 1.1f}));

  // and read back: shaped and scaled as it was saved
  Session reopened(display, ui.poster());
  reopened.setContentLibrary({library});
  reopened.open(path);
  settle(reopened, display, ui);
  ASSERT_EQ(reopened.document().scene->props.size(), 1u);
  const fv::doc::Prop& prop = reopened.document().scene->props[0];
  EXPECT_EQ(prop.shaping->dials, (fv::doc::DialValues{{"Gone", 0.3f}, {"Lift", 0.75f}}));
  ASSERT_EQ(prop.shaping->pose.size(), 1u);
  EXPECT_FLOAT_EQ(prop.shaping->pose[0].value, 1.1f);
  EXPECT_NEAR(display.scenes.back().bounds.max.y, 0.075f * 1.1f, 1e-5f);
  EXPECT_FALSE(reopened.modified());
}

TEST(Session, ADragsReshapesAreDrawnAsTheyComeNotDroppedForTheNewest) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  session.setContentLibrary({library});
  session.addDazAsset("People/Fig.duf", "character");
  settle(session, display, ui);
  const uint32_t id    = session.document().scene->props[0].id;
  const size_t   asked = display.scenes.size();
  using fv::doc::History;

  session.setDials(id, {{"Lift", 0.5f}}, "Set Lift", "dial Lift #1", History::Merge::Gesture);
  ASSERT_TRUE(ui.runNext());  // reshaped: into the version, which goes to be posed
  // the drag goes on while it is posed: a version of new dials, its model not reshaped yet, and its reshape
  session.setDials(id, {{"Lift", 0.9f}}, "Set Lift", "dial Lift #1", History::Merge::Gesture);
  ASSERT_TRUE(ui.waitForJobs(2));  // the one posed, and the next reshape, whichever comes first
  ASSERT_TRUE(ui.runNext());
  ASSERT_TRUE(ui.runNext());
  // the one posed is drawn on the way, not dropped for the newest
  ASSERT_EQ(display.scenes.size(), asked + 1);
  EXPECT_NEAR(display.scenes.back().bounds.max.y, 0.05f, 1e-5f);
  settle(session, display, ui);
  EXPECT_NEAR(display.scenes.back().bounds.max.y, 0.09f, 1e-5f);
  EXPECT_EQ(session.history().undoLabel(), "Set Lift");
  session.undo();
  EXPECT_TRUE(dialsOf(session, id).empty());  // one step
}

TEST(Session, AReshapeAskedForBeforeAnUndoDoesntGoIntoTheVersionAfterIt) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  session.setContentLibrary({library});
  session.addDazAsset("People/Fig.duf", "character");
  settle(session, display, ui);
  const uint32_t id     = session.document().scene->props[0].id;
  const auto     before = session.document().scene;

  session.setDials(id, {{"Lift", 0.75f}}, "Set Lift");  // its reshape asked for
  session.undo();                                       // and undone before it lands
  EXPECT_EQ(session.document().scene, before);
  session.setDials(id, {{"Wide", 0.5f}}, "Set Wide");  // another edit, while it is on its way
  ASSERT_TRUE(ui.runNext());                           // the lift's reshape lands
  // not into the version now: it would show the lift undone until the next reshape lands
  EXPECT_EQ(session.document().scene->props[0].model, before->props[0].model);
  settle(session, display, ui);
  EXPECT_NEAR(display.scenes.back().bounds.max.y, 0.0f, 1e-5f);  // wide, not lifted
  EXPECT_NEAR(display.scenes.back().bounds.max.x, 1.05f, 1e-5f);
}

TEST(Session, StepsFarBackShareOneModelAndAreReshapedWhenGoneBackTo) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  session.setContentLibrary({library});
  session.addDazAsset("People/Fig.duf", "character");
  settle(session, display, ui);
  const uint32_t id      = session.document().scene->props[0].id;
  const auto     standIn = session.document().scene->props[0].model;  // the farthest step's
  constexpr int  kSteps  = 8;
  for(int step = 1; step <= kSteps; ++step) {
    session.setDials(id, {{"Lift", 0.1f * float(step)}}, "Set Lift");
    settle(session, display, ui);
  }
  // going back: the nearest steps have their own models, those further back the one
  std::vector<std::shared_ptr<const fv::scene::Model>> models;
  for(int step = 1; step < kSteps; ++step) {
    session.undo();
    models.push_back(session.document().scene->props[0].model);
  }
  constexpr size_t kNear = 4;  // Session's kShapedSteps
  for(size_t i = 0; i < models.size(); ++i) {
    if(i < kNear) {
      EXPECT_NE(models[i], standIn) << i;
      EXPECT_EQ(std::ranges::count(models, models[i]), 1) << i;
    } else
      EXPECT_EQ(models[i], standIn) << i;
  }
  // the step gone back to is reshaped at its own dials
  EXPECT_EQ(dialsOf(session, id), (fv::doc::DialValues{{"Lift", 0.1f}}));
  settle(session, display, ui);
  EXPECT_NEAR(display.scenes.back().bounds.max.y, 0.01f, 1e-5f);
  EXPECT_NE(session.document().scene->props[0].model, standIn);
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
  EXPECT_EQ(fv::doc::toWorld(*after, after->props[1]), glm::mat4(1.0f));  // at the origin
  EXPECT_EQ(after->props[1].kind, fv::doc::Prop::Kind::Daz);
  EXPECT_EQ(session.history().undoLabel(), "Add Box");  // an undo step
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
