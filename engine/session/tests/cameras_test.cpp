// Cameras through the session: looking through one (an undo step), the view's moves moving it (one step
// a drag, written once it ends), a locked one holding still, one that leans looked through leaning, its
// lens the Camera tab's, a scene file's active camera, and the markers
#include "engine/session/session.hpp"

#include "engine/scene/gizmo.hpp"

#include <gtest/gtest.h>
#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>

using fv::session::Display;
using fv::session::Session;
using Json = nlohmann::ordered_json;

namespace {

using namespace std::chrono_literals;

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

// The viewport, as the session sees it: the picks asked of it and the markers it was sent
struct FakeDisplay : Display {
  std::vector<glm::vec2>                      picks;
  std::vector<std::vector<fv::scene::Marker>> markers;

  void setStage(const fv::scene::Stage&) override {}
  void setFraming(const fv::scene::Framing&) override {}
  void setScene(std::shared_ptr<const fv::scene::RenderScene>, const fv::scene::Bounds&, std::function<void(Built)>) override {}
  void setEnvironmentImage(std::shared_ptr<const fv::scene::EnvironmentImage>, std::function<void(std::string)>) override {}
  void pick(glm::vec2 at, std::function<void(Pick)>) override { picks.push_back(at); }
  void setMarkers(std::vector<fv::scene::Marker> sent) override { markers.push_back(std::move(sent)); }
};

// a folder of the test's own: ctest runs each test in a process of its own, side by side
std::filesystem::path folder() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_session_cameras"
                                     / testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::create_directories(path);
  return path;
}

std::filesystem::path writeText(const std::string& name, const std::string& text) {
  std::ofstream(folder() / name, std::ios::binary) << text;
  return folder() / name;
}

// A scene of a camera 4 m back, looked through, a lamp, and a free view elsewhere
std::filesystem::path writeShot() {
  return writeText("shot.fvscene", R"({"version": 3, "props": [
    {"id": "p:1", "kind": "camera", "name": "Wide", "parent": null, "visible": true,
     "transform": {"t": [0, 1, 4], "r": [0, 0, 0, 1], "s": [1, 1, 1]},
     "camera": {"focalLength": 24, "targetDistance": 4, "locked": false, "flash": 0}},
    {"id": "p:2", "kind": "light", "name": "Lamp", "parent": null, "visible": true,
     "transform": {"t": [0, 1, 0], "r": [0, 0, 0, 1], "s": [1, 1, 1]}, "light": {"type": "point", "intensity": 6}}],
  "view": {"active": "p:1", "free": {"position": [3, 2, 3], "target": [0, 1, 0], "up": [0, 1, 0], "lens": {"focalLength": 50}}}})");
}

// A session with the shot open, its view's size known
struct Shot {
  FakeDisplay display;
  UiQueue     ui;
  Session     session{display, ui.poster()};
  uint32_t    wide = 0;
  Shot() {
    session.setViewSize(1200.0f, 800.0f);
    session.open(writeShot());
    EXPECT_TRUE(ui.runNext());  // read: the document
    wide = session.viewCamera();
  }
  const fv::doc::Prop& prop(uint32_t id) const { return *session.document().scene->find(id); }
  glm::vec3 at(uint32_t id) const { return glm::vec3(fv::doc::toWorld(*session.document().scene, prop(id))[3]); }
};

}  // namespace

TEST(SessionCameras, ASceneFileLooksThroughItsActiveCameraAndASaveKeepsItAndTheFreeView) {
  Shot shot;
  ASSERT_NE(shot.wide, 0u);
  EXPECT_EQ(shot.prop(shot.wide).name, "Wide");
  const fv::scene::CameraView& view = shot.session.document().stage.view;
  EXPECT_NEAR(glm::distance(view.eye, glm::vec3(0, 1, 4)), 0.0f, 1e-5f);
  EXPECT_NEAR(glm::distance(view.target, glm::vec3(0, 1, 0)), 0.0f, 1e-5f);
  EXPECT_FLOAT_EQ(view.lens.focalLengthMm, 24.0f);

  // saved as it was: the camera looked through, the free view the file's
  const std::filesystem::path path = folder() / "shot saved.fvscene";
  ASSERT_EQ(shot.session.save(path), "");
  std::ifstream in(path, std::ios::binary);
  const Json    file = Json::parse(in);
  EXPECT_EQ(file["view"]["active"], "p:1");
  EXPECT_EQ(file["view"]["free"]["position"], Json::parse("[3, 2, 3]"));

  // back to the free view the file gives, and to the camera again
  shot.session.lookThrough(0);
  EXPECT_EQ(shot.session.viewCamera(), 0u);
  EXPECT_NEAR(glm::distance(shot.session.document().stage.view.eye, glm::vec3(3, 2, 3)), 0.0f, 1e-4f);
  EXPECT_FLOAT_EQ(shot.session.document().stage.view.lens.focalLengthMm, 50.0f);
  shot.session.lookThrough(shot.wide);
  EXPECT_NEAR(glm::distance(shot.session.document().stage.view.eye, glm::vec3(0, 1, 4)), 0.0f, 1e-5f);
  EXPECT_EQ(shot.session.history().undoLabel(), "Look through Wide");  // each an undo step, as the old app's
}

TEST(SessionCameras, LookingThroughAnotherIsAnUndoStepAndAChangeToSave) {
  Shot shot;
  EXPECT_FALSE(shot.session.modified());
  shot.session.lookThrough(0);
  EXPECT_EQ(shot.session.history().undoLabel(), "Free view");
  EXPECT_TRUE(shot.session.modified());
  EXPECT_EQ(shot.session.document().scene->viewCamera, 0u);
  // undone: through the camera again, where it stands; redone: the free view where it was left
  shot.session.undo();
  EXPECT_EQ(shot.session.viewCamera(), shot.wide);
  EXPECT_NEAR(glm::distance(shot.session.document().stage.view.eye, glm::vec3(0, 1, 4)), 0.0f, 1e-5f);
  EXPECT_FALSE(shot.session.modified());
  shot.session.redo();
  EXPECT_EQ(shot.session.viewCamera(), 0u);
  EXPECT_NEAR(glm::distance(shot.session.document().stage.view.eye, glm::vec3(3, 2, 3)), 0.0f, 1e-4f);
  // the file says so once saved
  const std::filesystem::path path = folder() / "free.fvscene";
  ASSERT_EQ(shot.session.save(path), "");
  std::ifstream in(path, std::ios::binary);
  EXPECT_TRUE(Json::parse(in)["view"]["active"].is_null());
}

TEST(SessionCameras, TheViewsMovesMoveTheCameraLookedThroughADragOneStep) {
  Shot           shot;
  const uint32_t wide  = shot.wide;
  const auto     edits = shot.session.document().scene;
  shot.session.orbit(30.0f, 0.0f);
  shot.session.orbit(30.0f, 10.0f);
  // the view moves; the document waits for the drag to end
  EXPECT_GT(glm::distance(shot.session.document().stage.view.eye, glm::vec3(0, 1, 4)), 0.5f);
  EXPECT_EQ(shot.session.document().scene, edits);
  EXPECT_FALSE(shot.session.history().canUndo());
  shot.session.endViewGesture();
  const glm::vec3 moved = shot.at(wide);
  EXPECT_GT(glm::distance(moved, glm::vec3(0, 1, 4)), 0.5f);
  EXPECT_NEAR(glm::distance(moved, shot.session.document().stage.view.eye), 0.0f, 1e-4f);
  // still looking at what the view orbits, as far ahead
  EXPECT_NEAR(shot.prop(wide).camera->targetDistance, 4.0f, 1e-4f);
  EXPECT_EQ(shot.session.history().undoLabel(), "Move Wide");
  shot.session.orbit(30.0f, 0.0f);  // another drag: another step
  shot.session.endViewGesture();
  // the wheel's turns until it rests: one more
  shot.session.dolly(1.0f);
  shot.session.dolly(1.0f);
  shot.session.endViewGesture();
  shot.session.undo();
  shot.session.undo();
  EXPECT_NEAR(glm::distance(shot.at(wide), moved), 0.0f, 1e-4f);
  shot.session.undo();  // the first drag, whole
  EXPECT_NEAR(glm::distance(shot.at(wide), glm::vec3(0, 1, 4)), 0.0f, 1e-4f);
  // and the view went back with it
  EXPECT_NEAR(glm::distance(shot.session.document().stage.view.eye, glm::vec3(0, 1, 4)), 0.0f, 1e-4f);
  EXPECT_FALSE(shot.session.history().canUndo());

  // the free view moves on its own
  shot.session.lookThrough(0);
  shot.session.orbit(30.0f, 0.0f);
  shot.session.endViewGesture();
  EXPECT_EQ(shot.session.history().undoLabel(), "Free view");
}

TEST(SessionCameras, AMoveNotYetWrittenGoesBeforeAnEditOfTheCameraAnUndoOrASave) {
  Shot shot;
  shot.session.orbit(30.0f, 0.0f);  // the drag goes on
  fv::doc::PropCamera camera = *shot.prop(shot.wide).camera;
  camera.locked              = true;
  shot.session.setCamera(shot.wide, camera);
  EXPECT_EQ(shot.session.history().undoLabel(), "Lock Wide");
  const glm::vec3 moved = shot.at(shot.wide);
  EXPECT_GT(glm::distance(moved, glm::vec3(0, 1, 4)), 0.5f);  // its move kept under the lock
  shot.session.undo();
  EXPECT_EQ(shot.session.history().undoLabel(), "Move Wide");
  shot.session.undo();
  EXPECT_FALSE(shot.session.history().canUndo());
  // an undo in the middle of a drag undoes the drag so far
  shot.session.orbit(30.0f, 0.0f);
  shot.session.undo();
  EXPECT_NEAR(glm::distance(shot.session.document().stage.view.eye, glm::vec3(0, 1, 4)), 0.0f, 1e-4f);
  EXPECT_EQ(shot.session.history().redoLabel(), "Move Wide");
  // and a save writes where it went
  shot.session.orbit(30.0f, 0.0f);
  ASSERT_EQ(shot.session.save(folder() / "moved.fvscene"), "");
  EXPECT_NEAR(glm::distance(shot.at(shot.wide), shot.session.document().stage.view.eye), 0.0f, 1e-4f);
}

TEST(SessionCameras, ACameraThatLeansIsLookedThroughLeaningAndKeepsItsLeanAsTheViewMoves) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setViewSize(1200.0f, 800.0f);
  // a Dutch angle: 15 degrees about its own Z
  session.open(writeText("dutch.fvscene", R"({"version": 3, "props": [
    {"id": "p:1", "kind": "camera", "name": "Dutch", "parent": null, "visible": true,
     "transform": {"t": [0, 1, 4], "r": [0, 0, 0.1305262, 0.9914449], "s": [1, 1, 1]}, "camera": {"targetDistance": 4}}],
  "view": {"active": "p:1", "free": {"position": [3, 2, 3], "target": [0, 1, 0], "up": [0, 1, 0]}}})"));
  ASSERT_TRUE(ui.runNext());
  const uint32_t dutch = session.viewCamera();
  ASSERT_NE(dutch, 0u);
  EXPECT_NEAR(session.document().stage.view.rollDeg, 15.0f, 1e-3f);
  const auto leanOf = [&] {
    const fv::doc::Scene& scene = *session.document().scene;
    return fv::scene::viewThrough(fv::doc::toWorld(scene, *scene.find(dutch)), 1.0f, {}).rollDeg;
  };
  session.orbit(40.0f, 10.0f);
  session.endViewGesture();
  EXPECT_NEAR(session.document().stage.view.rollDeg, 15.0f, 1e-3f);
  EXPECT_NEAR(leanOf(), 15.0f, 1e-2f);  // written back leaning
  // the free view stands upright
  session.lookThrough(0);
  EXPECT_FLOAT_EQ(session.document().stage.view.rollDeg, 0.0f);
}

TEST(SessionCameras, AFileThatOnlySetsTheStageOpenedThroughACameraIsTheFreeViewToGoBackTo) {
  Shot            shot;
  const glm::vec3 eye = shot.session.document().stage.view.eye;
  shot.session.open(writeText("light.fvscene", R"({"version": 3, "lighting": {"envIntensity": 2},
  "view": {"free": {"position": [-5, 1, 0], "target": [0, 1, 0], "up": [0, 1, 0]}}})"));
  // the shot's draw on its way, then the file read
  while(shot.ui.runNext(500ms)) {
  }
  // still through the camera, which didn't move, the view with it
  EXPECT_EQ(shot.session.viewCamera(), shot.wide);
  EXPECT_NEAR(glm::distance(shot.session.document().stage.view.eye, eye), 0.0f, 1e-5f);
  EXPECT_NEAR(glm::distance(shot.at(shot.wide), glm::vec3(0, 1, 4)), 0.0f, 1e-6f);
  // its light a lighting step, as the Light tab's, and nothing of the camera
  EXPECT_EQ(shot.session.history().undoLabel(), "Lighting");
  EXPECT_FLOAT_EQ(shot.session.document().stage.surroundings.environment.intensity, 2.0f);
  // and the file's view is where the free view is
  shot.session.lookThrough(0);
  EXPECT_NEAR(glm::distance(shot.session.document().stage.view.eye, glm::vec3(-5, 1, 0)), 0.0f, 1e-4f);
}

TEST(SessionCameras, ALockedCameraHoldsTheViewStillAndSaysSoOnce) {
  Shot                shot;
  fv::doc::PropCamera camera = *shot.prop(shot.wide).camera;
  camera.locked              = true;
  shot.session.setCamera(shot.wide, camera);
  EXPECT_EQ(shot.session.history().undoLabel(), "Lock Wide");
  const glm::vec3 eye = shot.session.document().stage.view.eye;
  shot.session.orbit(30.0f, 0.0f);
  shot.session.dolly(2.0f);
  shot.session.frameScene();
  EXPECT_EQ(shot.session.document().stage.view.eye, eye);
  EXPECT_EQ(shot.session.history().undoLabel(), "Lock Wide");
  const auto notices = shot.session.takeNotices();
  ASSERT_EQ(notices.size(), 1u);
  EXPECT_NE(notices[0].text.find("Wide is locked"), std::string::npos);
  // a turntable's frame shows all the same, and moves nothing
  fv::scene::CameraView turned = shot.session.document().stage.view;
  turned.eye                   = {4, 1, 0};
  shot.session.showView(turned);
  EXPECT_NEAR(glm::distance(shot.session.document().stage.view.eye, glm::vec3(4, 1, 0)), 0.0f, 1e-5f);
  EXPECT_NEAR(glm::distance(shot.at(shot.wide), glm::vec3(0, 1, 4)), 0.0f, 1e-6f);
}

TEST(SessionCameras, TheLensIsTheCameraLookedThroughsAnEditOfIt) {
  Shot            shot;
  fv::scene::Lens lens = shot.session.document().stage.view.lens;
  lens.focalLengthMm   = 35.0f;
  shot.session.setLens(lens);
  EXPECT_FLOAT_EQ(shot.prop(shot.wide).camera->lens.focalLengthMm, 35.0f);
  EXPECT_FLOAT_EQ(shot.session.document().stage.view.lens.focalLengthMm, 35.0f);
  EXPECT_EQ(shot.session.history().undoLabel(), "Change the lens of Wide");
  shot.session.undo();
  EXPECT_FLOAT_EQ(shot.session.document().stage.view.lens.focalLengthMm, 24.0f);
  // the free view's own lens is as it was left
  shot.session.lookThrough(0);
  EXPECT_FLOAT_EQ(shot.session.document().stage.view.lens.focalLengthMm, 50.0f);
}

TEST(SessionCameras, RemovingTheCameraLookedThroughGoesBackToTheFreeView) {
  Shot shot;
  shot.session.removeProps({shot.wide});
  EXPECT_EQ(shot.session.viewCamera(), 0u);
  EXPECT_NEAR(glm::distance(shot.session.document().stage.view.eye, glm::vec3(3, 2, 3)), 0.0f, 1e-4f);
  // one step: undone, it is back and looked through
  EXPECT_EQ(shot.session.history().undoLabel(), "Remove Wide");
  shot.session.undo();
  EXPECT_EQ(shot.session.viewCamera(), shot.wide);
  EXPECT_FALSE(shot.session.history().canUndo());
}

TEST(SessionCameras, TheCamerasAndLightsAreMarkersAndAClickNearOnePicksItsProp) {
  Shot shot;
  ASSERT_FALSE(shot.display.markers.empty());
  // the camera looked through isn't drawn: the lamp alone
  ASSERT_EQ(shot.display.markers.back().size(), 1u);
  const fv::scene::Marker lamp = shot.display.markers.back()[0];
  EXPECT_EQ(lamp.kind, fv::scene::Marker::Kind::PointLight);
  // a click near it selects it on the CPU, with no pick on the GPU
  const fv::scene::RayFrame ray    = fv::scene::rayFrame(shot.session.document().stage.view, {}, 1200, 800);
  const glm::vec2           anchor = *fv::scene::projectToPicture(ray, {1200.0f, 800.0f}, glm::vec3(lamp.toWorld[3]));
  shot.session.pickAt((anchor + glm::vec2(5.0f, 0.0f)) / glm::vec2(1200.0f, 800.0f));
  EXPECT_EQ(shot.session.selected(), lamp.prop);
  EXPECT_TRUE(shot.display.picks.empty());
  EXPECT_EQ(shot.display.markers.back().back().color, glm::vec4(1.0f, 0.62f, 0.2f, 1.0f));  // drawn selected
  // a click far from it is the GPU's
  shot.session.pickAt({0.1f, 0.1f});
  EXPECT_EQ(shot.display.picks.size(), 1u);

  // from the free view the camera shows too; hidden, they don't
  shot.session.lookThrough(0);
  EXPECT_EQ(shot.display.markers.back().size(), 2u);
  shot.session.setMarkersShown(false);
  EXPECT_TRUE(shot.display.markers.back().empty());
}

TEST(SessionCameras, AViewsDragThroughACameraKeepsUpWithThePointer) {
  Shot          shot;
  int           changes = 0;  // what the panels would read again
  constexpr int kMoves  = 500;
  shot.session.setDocumentListener([&] { ++changes; });
  const auto start = std::chrono::steady_clock::now();
  for(int move = 0; move < kMoves; ++move)
    shot.session.orbit(1.0f, 0.5f);
  shot.session.endViewGesture();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / kMoves;
  std::printf("[ measure ] a move of the view through a camera, its drag written once it ends, in %.4f ms\n", ms);
  EXPECT_EQ(changes, 1);  // the drag's end, not each move
  EXPECT_EQ(shot.session.history().undoLabel(), "Move Wide");
  shot.session.undo();
  EXPECT_FALSE(shot.session.history().canUndo());  // the whole drag, one step
  EXPECT_LT(ms, 0.1);
}

TEST(SessionCameras, TheViewThroughAKeyedCameraAndAKeyedLampsMarkerFollowEveryFramePlayed) {
  Shot           shot;
  const uint32_t wide = shot.wide;
  uint32_t       lamp = 0;
  for(const fv::doc::Prop& prop : shot.session.document().scene->props)
    if(prop.light)
      lamp = prop.id;
  ASSERT_NE(lamp, 0u);
  // each keyed where it stands at 0, and 2 m along x at 1 s (auto-key)
  shot.session.seek(0.0f);
  shot.session.setKey(wide);
  shot.session.setKey(lamp);
  shot.session.seek(1.0f);
  for(const uint32_t id : {wide, lamp}) {
    fv::scene::Transform moved = shot.prop(id).placement;
    moved.translation.x += 2.0f;
    shot.session.setPlacement(id, moved);
  }
  ASSERT_EQ(shot.prop(wide).animation->keys.placement.size(), 2u);
  shot.session.seek(0.0f);
  shot.session.play();
  // frames well inside the panels' tenth of a second: the view and the marker are where each frame has them
  for(int frame = 0; frame < 4; ++frame) {
    std::this_thread::sleep_for(15ms);
    shot.session.tickAnimation();
    ASSERT_TRUE(shot.session.playback().playing);
    EXPECT_GT(shot.at(wide).x, 0.0f);
    EXPECT_NEAR(glm::distance(shot.session.document().stage.view.eye, shot.at(wide)), 0.0f, 1e-4f) << "frame " << frame;
    ASSERT_FALSE(shot.display.markers.empty());
    ASSERT_EQ(shot.display.markers.back().size(), 1u);  // the camera looked through has none
    EXPECT_NEAR(glm::distance(glm::vec3(shot.display.markers.back()[0].toWorld[3]), shot.at(lamp)), 0.0f, 1e-4f)
        << "frame " << frame;
  }
  shot.session.pause();
}
