// A figure walked by the keys and put through its gaits: the controller that moves it, its steps as no undo
// step and its walk as one, its own pose back as it stops, and a gait on the timeline kept by a scene file
#include "engine/session/session.hpp"
#include "engine/session/walker.hpp"

#include "engine/daz/editable.hpp"
#include "engine/daz/gait.hpp"
#include "engine/daz/pose.hpp"
#include "engine/daz/pose_clip.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <format>
#include <fstream>
#include <numbers>
#include <mutex>

using fv::daz::Motion;
using fv::session::Display;
using fv::session::Session;
using fv::session::Walker;
using fv::session::WalkTuning;

namespace {

using namespace std::chrono_literals;

// A display's frame, seconds: the step the app's timer takes
constexpr float kFrame = 1.0f / 60.0f;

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

// The viewport, as the session sees it: the scenes it is asked to build, built when the test says
struct FakeDisplay : Display {
  struct Asked {
    std::shared_ptr<const fv::scene::RenderScene> scene;
    std::function<void(Built)>                    done;
  };
  std::vector<Asked> scenes;
  void               setStage(const fv::scene::Stage&) override {}
  void               setFraming(const fv::scene::Framing&) override {}
  void setScene(std::shared_ptr<const fv::scene::RenderScene> scene, const fv::scene::Bounds&, std::function<void(Built)> done) override {
    scenes.push_back({std::move(scene), std::move(done)});
  }
  void setEnvironmentImage(std::shared_ptr<const fv::scene::EnvironmentImage>, std::function<void(std::string)> done) override {
    done({});
  }
};

std::filesystem::path folder() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_session_walk"
                                     / testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::create_directories(path);
  return path;
}

// Runs what the session hands back, the display building each scene it is asked for, until nothing is
// on its way
void settle(Session& session, FakeDisplay& display, UiQueue& ui) {
  for(int jobs = 0; jobs < 400; ++jobs) {
    for(FakeDisplay::Asked& asked : display.scenes)
      if(asked.done)
        std::exchange(asked.done, nullptr)({.triangles = asked.scene->placedTriangleCount()});
    if(!session.sceneInfo().loading)
      return;
    ASSERT_TRUE(ui.runNext());
  }
  FAIL() << "the session never settled";
}

// A content library of a figure with Genesis 9's legs and hip (its joints, axes and rotation orders) and
// a body skinned to its hip, and of one with no legs
std::filesystem::path writeLibrary() {
  const std::filesystem::path library = folder() / "library";
  const auto                  put     = [&](const std::string& file, const std::string& text) {
    std::filesystem::create_directories((library / file).parent_path());
    std::ofstream(library / file, std::ios::binary) << text;
  };
  const auto bone = [](const std::string& id, const std::string& parent, const std::string& order, float x, float y,
                       float z, float ox, float oy, float oz) {
    return std::format(R"({{"id": "{}", "type": "bone", "parent": "#{}", "rotation_order": "{}",
       "center_point": [{{"id": "x", "value": {}}}, {{"id": "y", "value": {}}}, {{"id": "z", "value": {}}}],
       "orientation": [{{"id": "x", "value": {}}}, {{"id": "y", "value": {}}}, {{"id": "z", "value": {}}}]}})",
                       id, parent, order, x, y, z, ox, oy, oz);
  };
  std::string nodes = R"({"id": "Walker", "type": "figure"}, )" + bone("hip", "Walker", "YZX", 0, 97.1f, 0.5f, 0, 0, 0)
                      + ", " + bone("pelvis", "hip", "YZX", 0, 99.0f, -0.3f, 0, 0, 0) + ", "
                      + bone("spine1", "hip", "YZX", 0, 98.9f, -0.8f, 0, 0, 0);
  for(const char side : {'l', 'r'}) {
    const float       x = side == 'l' ? 1.0f : -1.0f;
    const std::string s(1, side);
    nodes += ", " + bone(s + "_thigh", "pelvis", "YZX", x * 7.6f, 88.7f, -0.4f, 1.9f, x * 5.0f, x * 2.5f);
    nodes += ", " + bone(s + "_shin", s + "_thigh", "YZX", x * 9.3f, 48.2f, -1.8f, 4.0f, x * 6.8f, x * 2.5f);
    nodes += ", " + bone(s + "_foot", s + "_shin", "ZYX", x * 11.0f, 6.4f, -4.6f, 20.8f, x * 14.1f, x * 0.9f);
    nodes += ", " + bone(s + "_toes", s + "_foot", "ZYX", x * 14.4f, 1.7f, 8.3f, 0.0f, x * 14.1f, x * 0.9f);
  }
  put("data/walker/walker.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 6, "values": [[-10, 0, 0], [10, 0, 0], [-10, 100, 0], [10, 100, 0], [-10, 160, 0], [10, 160, 0]]},
      "polygon_material_groups": {"count": 1, "values": ["Skin"]},
      "polylist": {"count": 2, "values": [[0, 0, 1, 3, 2], [0, 2, 3, 5, 4]]}}],
    "node_library": [)" + nodes + R"(],
    "modifier_library": [{"id": "SkinBinding", "skin": {"geometry": "#body", "joints": [
      {"id": "hip", "node": "#hip", "node_weights": {"values": [[0, 1], [1, 1], [2, 1], [3, 1], [4, 1], [5, 1]]}}]}}]})");
  put("People/Walker.duf", R"({"asset_info": {"type": "figure"}, "scene": {
    "nodes": [{"id": "Walker", "url": "/data/walker/walker.dsf#Walker", "geometries": [{"id": "Walker-1", "url": "/data/walker/walker.dsf#body"}]}],
    "modifiers": [{"id": "SkinBinding", "url": "/data/walker/walker.dsf#SkinBinding"}]}})");
  put("data/stump/stump.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 4, "values": [[0, 0, 0], [100, 0, 0], [0, 0, 100], [100, 0, 100]]},
      "polygon_material_groups": {"count": 1, "values": ["Skin"]}, "polylist": {"count": 1, "values": [[0, 0, 1, 3, 2]]}}],
    "node_library": [{"id": "Stump", "type": "figure"}, {"id": "arm", "type": "bone", "parent": "#Stump", "center_point": [{"id": "x", "value": 50}]}],
    "modifier_library": [{"id": "SkinBinding", "skin": {"geometry": "#body", "joints": [
      {"id": "arm", "node": "#arm", "node_weights": {"values": [[0, 1], [1, 1], [2, 1], [3, 1]]}}]}}]})");
  put("People/Stump.duf", R"({"asset_info": {"type": "figure"}, "scene": {
    "nodes": [{"id": "Stump", "url": "/data/stump/stump.dsf#Stump", "geometries": [{"id": "Stump-1", "url": "/data/stump/stump.dsf#body"}]}],
    "modifiers": [{"id": "SkinBinding", "url": "/data/stump/stump.dsf#SkinBinding"}]}})");
  return library;
}

uint32_t addFigure(Session& session, FakeDisplay& display, UiQueue& ui, const std::filesystem::path& library, const std::string& file = "People/Walker.duf") {
  session.setContentLibrary({library});
  session.setViewSize(800, 600);
  session.addDazAsset(file, "character");
  settle(session, display, ui);
  return session.document().scene->props.empty() ? 0 : session.document().scene->props.back().id;
}

const fv::doc::Prop& propOf(const Session& session, uint32_t id) {
  return *session.document().scene->find(id);
}

// Where figure `id`'s pose sets `bone`'s rotation about `axis`, its files' value without one
float turnOf(const Session& session, uint32_t id, std::string_view bone, int axis) {
  const fv::doc::Prop&     prop = propOf(session, id);
  const fv::daz::PoseBone* b    = prop.figure->poseRig().find(bone);
  const fv::daz::PoseAxis* a    = b ? b->find(Motion::Rotation, axis) : nullptr;
  return a ? fv::daz::poseValueOf(*prop.shaping, *b, *a) : 0.0f;
}

// Steps a walk of `seconds` a display's frame at a time
void walkFor(Session& session, float seconds) {
  for(float t = 0.0f; t < seconds; t += kFrame)
    session.stepWalking(kFrame);
}
}  // namespace

TEST(Walker, SetsOffAndStopsAtItsPace) {
  const WalkTuning tuning;
  Walker           walker;
  for(int frame = 0; frame < 60; ++frame)
    fv::session::stepWalker(walker, {.way = {0.0f, 1.0f}}, kFrame, tuning, 1.4f, 2.4f, 8.0f);
  EXPECT_NEAR(walker.speed, tuning.walkSpeed, 1e-4f);  // a walk's pace within its speedUp
  EXPECT_NEAR(walker.heading, 0.0f, 1e-5f);
  EXPECT_GT(walker.position.z, 0.8f);
  EXPECT_NEAR(walker.position.x, 0.0f, 1e-5f);
  EXPECT_EQ(fv::session::gaitShares(walker, tuning).stride, 1.0f);
  EXPECT_EQ(fv::session::gaitShares(walker, tuning).run, 0.0f);
  // running: a run's pace, its gait a run's
  for(int frame = 0; frame < 120; ++frame)
    fv::session::stepWalker(walker, {.way = {0.0f, 1.0f}, .run = true}, kFrame, tuning, 1.4f, 2.4f, 8.0f);
  EXPECT_NEAR(walker.speed, tuning.runSpeed, 1e-4f);
  EXPECT_EQ(fv::session::gaitShares(walker, tuning).run, 1.0f);
  // let go: standing within a run's pace over a walk's slowDown
  for(int frame = 0; frame < 60; ++frame)
    fv::session::stepWalker(walker, {}, kFrame, tuning, 1.4f, 2.4f, 8.0f);
  EXPECT_EQ(walker.speed, 0.0f);
  EXPECT_EQ(fv::session::gaitShares(walker, tuning).stride, 0.0f);
}

TEST(Walker, StridesAsFarAsItGoes) {
  // at a walk's pace a cycle a stride: its feet keep their place as it goes
  const WalkTuning tuning{.walkSpeed = 1.4f, .runSpeed = 3.0f};
  Walker           walker{.speed = 1.4f};
  fv::session::stepWalker(walker, {.way = {0.0f, 1.0f}}, 0.25f, tuning, 1.4f, 2.4f, 8.0f);
  EXPECT_NEAR(walker.stride, 0.25f, 1e-5f);  // 0.35 m of a 1.4 m stride
  EXPECT_NEAR(walker.idle, 0.25f / 8.0f, 1e-6f);
}

TEST(Walker, TurnsTowardTheWayAskedAndSlowsToTurn) {
  const WalkTuning tuning;
  Walker           walker{.speed = tuning.walkSpeed};
  // asked straight back: it turns at its rate, slowing as it does
  fv::session::stepWalker(walker, {.way = {0.0f, -1.0f}}, kFrame, tuning, 1.4f, 2.4f, 8.0f);
  EXPECT_NEAR(std::abs(walker.heading), tuning.turnRate * kFrame, 1e-5f);
  EXPECT_LT(walker.speed, tuning.walkSpeed);
  for(int frame = 0; frame < 60; ++frame)
    fv::session::stepWalker(walker, {.way = {1.0f, 0.0f}}, kFrame, tuning, 1.4f, 2.4f, 8.0f);
  EXPECT_NEAR(walker.heading, std::numbers::pi_v<float> / 2.0f, 1e-4f);  // facing +x
  const glm::vec2 ahead = fv::session::facing(walker.heading);
  EXPECT_NEAR(ahead.x, 1.0f, 1e-4f);
}

TEST(SessionWalk, AFigureWithoutLegsCantWalk) {
  FakeDisplay    display;
  UiQueue        ui;
  Session        session(display, ui.poster());
  const uint32_t id = addFigure(session, display, ui, writeLibrary(), "People/Stump.duf");
  ASSERT_NE(id, 0u);
  session.takeNotices();
  EXPECT_FALSE(session.startWalking(id));
  EXPECT_EQ(session.walking(), 0u);
  const std::vector<Session::Notice> notices = session.takeNotices();
  ASSERT_EQ(notices.size(), 1u);
  EXPECT_NE(notices[0].text.find("no hip, legs and feet"), std::string::npos);
  // nor be put through a gait
  session.putGait(id, fv::daz::Gait::Walk);
  EXPECT_FALSE(propOf(session, id).animation);
}

TEST(SessionWalk, WalksWhereTheKeysAskAndStopsAsOneStepInItsOwnPose) {
  FakeDisplay    display;
  UiQueue        ui;
  Session        session(display, ui.poster());
  const uint32_t id = addFigure(session, display, ui, writeLibrary());
  ASSERT_NE(id, 0u);
  // posed by the user: a thigh lifted, a foot turned
  const fv::daz::PoseValue lifted[] = {{.bone = "l_thigh", .motion = Motion::Rotation, .axis = 0, .value = -30.0f}};
  session.setPose(id, lifted, "Pose");
  settle(session, display, ui);
  const std::string stepsBefore = session.history().undoLabel();
  int               told        = 0;
  session.setWalkListener([&] { ++told; });

  ASSERT_TRUE(session.startWalking(id));
  EXPECT_EQ(session.walking(), id);
  EXPECT_EQ(told, 1);
  // the view behind it, looking at its chest
  const fv::scene::CameraView view = session.document().stage.view;
  EXPECT_LT(view.eye.z, view.target.z);
  EXPECT_GT(view.target.y, 1.0f);
  // walked ahead (away from the view) for two seconds: well on its way, striding, no undo step for it
  session.setWalkInput({.move = {0.0f, 1.0f}});
  walkFor(session, 2.0f);
  settle(session, display, ui);
  const fv::doc::Prop& walking = propOf(session, id);
  EXPECT_GT(walking.placement.translation.z, 1.5f);
  EXPECT_NEAR(walking.placement.translation.x, 0.0f, 1e-3f);
  EXPECT_NE(turnOf(session, id, "l_thigh", 0), -30.0f);  // its gait, not the user's pose
  EXPECT_EQ(session.history().undoLabel(), stepsBefore);
  // the view went with it
  EXPECT_GT(session.document().stage.view.target.z, 1.0f);
  // to its right, as the view looks: -x, the view looking along +z
  session.setWalkInput({.move = {1.0f, 0.0f}});
  walkFor(session, 2.0f);
  EXPECT_LT(propOf(session, id).placement.translation.x, -0.5f);

  const glm::vec3 went = propOf(session, id).placement.translation;
  session.stopWalking();
  settle(session, display, ui);
  EXPECT_EQ(session.walking(), 0u);
  EXPECT_EQ(told, 2);
  // where it went, in its own pose, one undo step
  EXPECT_EQ(propOf(session, id).placement.translation, went);
  EXPECT_FLOAT_EQ(turnOf(session, id, "l_thigh", 0), -30.0f);
  EXPECT_EQ(turnOf(session, id, "r_thigh", 0), 0.0f);
  EXPECT_EQ(session.history().undoLabel(), "Walk Walker");
  session.undo();
  settle(session, display, ui);
  EXPECT_EQ(propOf(session, id).placement.translation, glm::vec3(0.0f));
  EXPECT_FLOAT_EQ(turnOf(session, id, "l_thigh", 0), -30.0f);
  EXPECT_EQ(session.history().undoLabel(), stepsBefore);
}

TEST(SessionWalk, AWalkThatWentNowhereLeavesTheDocumentAsItWas) {
  FakeDisplay    display;
  UiQueue        ui;
  Session        session(display, ui.poster());
  const uint32_t id = addFigure(session, display, ui, writeLibrary());
  ASSERT_NE(id, 0u);
  const auto version = session.document().scene;
  ASSERT_TRUE(session.startWalking(id));
  walkFor(session, 1.0f);  // standing at ease, breathing
  settle(session, display, ui);
  session.stopWalking();
  EXPECT_EQ(session.document().scene, version);
}

TEST(SessionWalk, AnUndoWhileWalkingUndoesTheWalk) {
  FakeDisplay    display;
  UiQueue        ui;
  Session        session(display, ui.poster());
  const uint32_t id = addFigure(session, display, ui, writeLibrary());
  ASSERT_NE(id, 0u);
  ASSERT_TRUE(session.startWalking(id));
  session.setWalkInput({.move = {0.0f, 1.0f}, .run = true});
  walkFor(session, 1.5f);
  EXPECT_GT(propOf(session, id).placement.translation.z, 1.5f);  // running
  session.undo();
  settle(session, display, ui);
  EXPECT_EQ(session.walking(), 0u);
  EXPECT_EQ(propOf(session, id).placement.translation, glm::vec3(0.0f));
  EXPECT_EQ(turnOf(session, id, "l_thigh", 0), 0.0f);
  EXPECT_EQ(session.history().redoLabel(), "Walk Walker");
}

TEST(SessionWalk, AFigureGoneEndsItsWalk) {
  FakeDisplay    display;
  UiQueue        ui;
  Session        session(display, ui.poster());
  const uint32_t id = addFigure(session, display, ui, writeLibrary());
  ASSERT_NE(id, 0u);
  ASSERT_TRUE(session.startWalking(id));
  session.removeProps({id});
  session.stepWalking(kFrame);
  EXPECT_EQ(session.walking(), 0u);
  EXPECT_TRUE(session.document().scene->props.empty());
}

TEST(SessionWalk, AGaitIsADazAnimationSavedAndMadeAgainAsItOpens) {
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const std::filesystem::path library = writeLibrary();
  const uint32_t              id      = addFigure(session, display, ui, library);
  ASSERT_NE(id, 0u);
  session.putGait(id, fv::daz::Gait::Run);
  settle(session, display, ui);
  {
    const fv::doc::Prop& prop = propOf(session, id);
    ASSERT_TRUE(prop.animation && prop.animation->figure && prop.animation->figure->clip);
    EXPECT_EQ(prop.animation->figure->asset, "fv:gait/run");
    EXPECT_EQ(prop.animation->figure->name, "Light run");
    EXPECT_FLOAT_EQ(prop.animation->figure->duration, fv::daz::gaitCycle(fv::daz::Gait::Run));
  }
  EXPECT_TRUE(session.playback().playing);
  EXPECT_TRUE(session.playback().loop);
  EXPECT_EQ(session.history().undoLabel(), "Put Light run on Walker");
  // a frame of it: its legs apart
  session.seek(0.0f);
  settle(session, display, ui);
  EXPECT_NE(turnOf(session, id, "l_thigh", 0), turnOf(session, id, "r_thigh", 0));

  const std::filesystem::path file = folder() / "run.fvscene";
  ASSERT_EQ(session.save(file), "");
  Session reopened(display, ui.poster());
  reopened.setContentLibrary({library});
  reopened.open(file);
  settle(reopened, display, ui);
  ASSERT_EQ(reopened.document().scene->props.size(), 1u);
  const fv::doc::Prop& prop = reopened.document().scene->props[0];
  ASSERT_TRUE(prop.animation && prop.animation->figure);
  EXPECT_EQ(prop.animation->figure->name, "Light run");
  ASSERT_TRUE(prop.animation->figure->clip);  // made again, not read from a file
  EXPECT_FLOAT_EQ(prop.animation->figure->duration, fv::daz::gaitCycle(fv::daz::Gait::Run));
  EXPECT_TRUE(reopened.takeErrors().empty());
}
