// The session's posing: a figure's bones set and undone, its correctives following, saved and read back;
// a pose preset; a click that picks a bone; the gizmo drawn at its joint and dragged; the eyes turned
#include "engine/session/session.hpp"

#include "engine/daz/editable.hpp"
#include "engine/daz/pose.hpp"
#include "engine/io/scene_file.hpp"
#include "engine/session/pose_gizmo.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <mutex>
#include <numbers>

using fv::daz::Motion;
using fv::daz::PoseValue;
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

// The viewport, as the session sees it: the scenes it builds at once, the gizmos it is sent, and a pick
// that meets what the test says
struct FakeDisplay : Display {
  struct Asked {
    std::shared_ptr<const fv::scene::RenderScene> scene;
    std::function<void(Built)>                    done;
  };
  std::vector<Asked>            scenes;
  std::vector<fv::scene::Gizmo> gizmos;
  Pick                          picked;
  void                          setStage(const fv::scene::Stage&) override {}
  void                          setFraming(const fv::scene::Framing&) override {}
  void setScene(std::shared_ptr<const fv::scene::RenderScene> scene, const fv::scene::Bounds&, std::function<void(Built)> done) override {
    scenes.push_back({std::move(scene), std::move(done)});
  }
  void setEnvironmentImage(std::shared_ptr<const fv::scene::EnvironmentImage>, std::function<void(std::string)> done) override {
    done({});
  }
  void pick(glm::vec2, std::function<void(Pick)> done) override { done(picked); }
  void setGizmo(const fv::scene::Gizmo& gizmo) override { gizmos.push_back(gizmo); }
};

std::filesystem::path folder() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_session_pose";
  std::filesystem::create_directories(path);
  return path;
}

// A content library of a figure lying on the floor (two quads along x, a metre each, the far one its
// arm's), its arm a bone that bends within limits and doesn't move, a joint corrective its bend drives
// (the arm's far edge up 10 cm at a full bend), an eye; and a pose preset that bends the arm past its
// limit over a second, lifts the figure, and turns a bone it hasn't
std::filesystem::path writeFigureLibrary() {
  const std::filesystem::path library = folder() / "library" / testing::UnitTest::GetInstance()->current_test_info()->name();
  const auto put = [&](const std::string& file, const std::string& text) {
    std::filesystem::create_directories((library / file).parent_path());
    std::ofstream(library / file, std::ios::binary) << text;
  };
  put("data/fig/fig.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 6, "values": [[0, 0, 0], [100, 0, 0], [200, 0, 0], [0, 0, 100], [100, 0, 100], [200, 0, 100]]},
      "polygon_material_groups": {"count": 1, "values": ["Skin"]},
      "polylist": {"count": 2, "values": [[0, 0, 0, 3, 4, 1], [0, 0, 1, 4, 5, 2]]}}],
    "node_library": [{"id": "Fig", "type": "figure"},
      {"id": "arm", "type": "bone", "label": "Arm", "parent": "#Fig", "rotation_order": "XYZ", "center_point": [{"id": "x", "value": 100}],
       "rotation": [{"id": "x", "label": "Twist", "min": -90, "max": 90, "clamped": true},
                    {"id": "y", "label": "Front-Back", "min": -90, "max": 90, "clamped": true},
                    {"id": "z", "label": "Bend", "min": -20, "max": 120, "clamped": true}],
       "translation": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}],
       "scale": [{"id": "x", "visible": false}, {"id": "y", "visible": false}, {"id": "z", "visible": false}],
       "general_scale": {"id": "general_scale", "visible": false}},
      {"id": "l_eye", "type": "bone", "label": "Left Eye", "parent": "#Fig", "rotation_order": "ZXY",
       "center_point": [{"id": "x", "value": 10}, {"id": "y", "value": 20}, {"id": "z", "value": 50}],
       "rotation": [{"id": "x", "min": -60, "max": 60, "clamped": true}, {"id": "y", "min": -60, "max": 60, "clamped": true},
                    {"id": "z", "locked": true}],
       "translation": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}],
       "scale": [{"id": "x", "visible": false}, {"id": "y", "visible": false}, {"id": "z", "visible": false}],
       "general_scale": {"id": "general_scale", "visible": false}}],
    "modifier_library": [{"id": "SkinBinding", "skin": {"geometry": "#body", "joints": [
      {"id": "Fig", "node": "#Fig", "node_weights": {"values": [[0, 1], [3, 1]]}},
      {"id": "arm", "node": "#arm", "node_weights": {"values": [[1, 1], [4, 1], [2, 1], [5, 1]]}}]}}]})");
  put("data/fig/Morphs/Test/pJCMArmBend.dsf", R"({"modifier_library": [
    {"id": "pJCMArmBend", "name": "pJCMArmBend", "parent": "#Fig", "channel": {"id": "value", "value": 0},
     "formulas": [{"output": "Fig:#pJCMArmBend?value", "operations": [{"op": "push", "url": "arm:#arm?rotation/z"}, {"op": "push", "val": 0.01}, {"op": "mult"}]}],
     "morph": {"vertex_count": 6, "deltas": {"values": [[5, 0, 10, 0]]}}}]})");
  put("People/Fig.duf", R"({"asset_info": {"type": "figure"}, "scene": {
    "nodes": [{"id": "Fig", "url": "/data/fig/fig.dsf#Fig", "geometries": [{"id": "Fig-1", "url": "/data/fig/fig.dsf#body"}]}],
    "modifiers": [{"id": "SkinBinding", "url": "/data/fig/fig.dsf#SkinBinding"}]}})");
  put("Poses/Wave.duf", R"({"asset_info": {"type": "preset_pose"}, "scene": {"animations": [
    {"url": "name://@selection/arm:?rotation/z/value", "keys": [[0, 0], [1, 150]]},
    {"url": "name://@selection/arm:?translation/x/value", "keys": [[0, 5]]},
    {"url": "name://@selection:?translation/y/value", "keys": [[0, 20]]},
    {"url": "name://@selection/tail:?rotation/x/value", "keys": [[0, 5]]}]}})");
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

// The figure added and drawn, and its id
uint32_t addFigure(Session& session, FakeDisplay& display, UiQueue& ui, const std::filesystem::path& library) {
  session.setContentLibrary({library});
  session.setViewSize(800, 600);
  session.addDazAsset("People/Fig.duf", "character");
  settle(session, display, ui);
  EXPECT_EQ(session.document().scene->props.size(), 1u);
  return session.document().scene->props.empty() ? 0 : session.document().scene->props[0].id;
}

const fv::doc::Prop& propOf(const Session& session, uint32_t id) {
  return *session.document().scene->find(id);
}

// Where the figure's pose sets `bone`'s channel, its files' value without one
float poseOf(const Session& session, uint32_t id, std::string_view bone, Motion motion, int axis) {
  const fv::doc::Prop&     prop = propOf(session, id);
  const fv::daz::PoseBone* b    = prop.figure->poseRig().find(bone);
  const fv::daz::PoseAxis* a    = b ? b->find(motion, axis) : nullptr;
  return a ? fv::daz::poseValueOf(*prop.shaping, *b, *a) : 0.0f;
}

uint32_t boneIndex(const Session& session, uint32_t id, std::string_view bone) {
  const fv::daz::PoseRig& rig = propOf(session, id).figure->poseRig();
  return uint32_t(rig.find(bone) - rig.bones.data());
}

// The view's camera, as the session hits and drags the gizmo through it
fv::scene::RayFrame viewRay(const Session& session) {
  return fv::scene::rayFrame(session.document().stage.view, {}, 800, 600);
}

// The point of the gizmo's ring `handle` at `angle` (radians from its basis' u), as a share of the view
glm::vec2 onRing(const Session& session, const fv::scene::Gizmo& gizmo, uint32_t handle, float angle) {
  const fv::scene::RayFrame ray = viewRay(session);
  const auto [u, v]             = fv::scene::ringBasis(gizmo.handles[handle].axis);
  const float radius            = gizmo.radius * fv::scene::worldPerHeight(ray, gizmo.center);
  const auto  pixel = fv::scene::projectToPicture(ray, {800.0f, 600.0f},
                                                  gizmo.center + radius * (u * std::cos(angle) + v * std::sin(angle)));
  EXPECT_TRUE(pixel);
  return pixel.value_or(glm::vec2(0.0f)) / glm::vec2(800.0f, 600.0f);
}
}  // namespace

TEST(SessionPose, ABonesChannelsAreAnUndoStepTheirCorrectivesFollowAndASaveKeepsThem) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  ASSERT_NE(id, 0u);
  const auto before = session.document().scene;

  // a bend past its limit held at it, its move (locked) left out: a version at once, posed after
  const std::vector<PoseValue> bend = {{.bone = "arm", .motion = Motion::Rotation, .axis = 2, .value = 150.0f},
                                       {.bone = "arm", .motion = Motion::Translation, .axis = 0, .value = 5.0f}};
  session.setPose(id, bend, "Set Arm Bend");
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 120.0f);
  EXPECT_EQ(propOf(session, id).shaping->pose.size(), 1u);
  EXPECT_EQ(session.history().undoLabel(), "Set Arm Bend");
  EXPECT_TRUE(session.sceneInfo().shaping);
  settle(session, display, ui);
  // posed: the arm's turn, and its corrective lifting the far edge 1.2 x 10 cm (formulas don't clamp it)
  const fv::doc::Prop& posed = propOf(session, id);
  ASSERT_TRUE(posed.shape);
  EXPECT_FLOAT_EQ(posed.shape->bones[*posed.figure->rig().find("arm")].channels.rotation.z, 120.0f);
  EXPECT_NEAR(posed.shape->meshes[0][5].y, 12.0f, 1e-4f);

  // a drag: one step, its last value
  for(const float value : {10.0f, 20.0f, 30.0f})
    session.setPose(id, std::vector<PoseValue>{{.bone = "arm", .motion = Motion::Rotation, .axis = 2, .value = value}},
                    "Set Arm Bend", "pose drag", fv::doc::History::Merge::Gesture);
  settle(session, display, ui);
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 30.0f);
  session.undo();
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 120.0f);
  session.undo();
  EXPECT_EQ(session.document().scene, before);
  session.redo();
  session.redo();
  settle(session, display, ui);

  // nothing new changes nothing; a value for what it doesn't pose isn't an edit
  const auto now = session.document().scene;
  session.setPose(id, std::vector<PoseValue>{{.bone = "arm", .motion = Motion::Rotation, .axis = 2, .value = 30.0f}}, "Set Arm Bend");
  session.setPose(id, std::vector<PoseValue>{{.bone = "tail", .motion = Motion::Rotation, .axis = 0, .value = 5.0f}}, "Set Tail");
  EXPECT_EQ(session.document().scene, now);

  // saved as the old app saved it ({bone, kind, axis, value}), and read back posed
  const std::filesystem::path path = folder() / "posed.fvscene";
  ASSERT_EQ(session.save(path), "");
  const fv::io::SceneFile file = fv::io::readSceneFile(path);
  ASSERT_TRUE(file.ok()) << file.error;
  using Saved = fv::io::SceneProp::PoseValue;
  ASSERT_EQ(file.props[0].pose.size(), 1u);
  EXPECT_EQ(file.props[0].pose[0], (Saved{"arm", Saved::Kind::Rotation, 2, 30.0f}));
  Session reopened(display, ui.poster());
  reopened.setContentLibrary({library});
  reopened.open(path);
  settle(reopened, display, ui);
  ASSERT_EQ(reopened.document().scene->props.size(), 1u);
  const uint32_t again = reopened.document().scene->props[0].id;
  EXPECT_FLOAT_EQ(poseOf(reopened, again, "arm", Motion::Rotation, 2), 30.0f);
  const fv::doc::Prop& read = propOf(reopened, again);
  EXPECT_FLOAT_EQ(read.shape->bones[*read.figure->rig().find("arm")].channels.rotation.z, 30.0f);
  EXPECT_FALSE(reopened.modified());
}

TEST(SessionPose, APosePresetPosesTheFigureWithinItsLimits) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  session.applyPosePreset(id, "Poses/Wave.duf");
  settle(session, display, ui);
  EXPECT_EQ(session.history().undoLabel(), "Put Wave on Fig");
  // its last key, within the bend's limits; the figure lifted; the arm's locked move left out
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 120.0f);
  EXPECT_FLOAT_EQ(poseOf(session, id, "Fig", Motion::Translation, 1), 20.0f);
  EXPECT_EQ(propOf(session, id).shaping->pose.size(), 2u);
  // said as the old app said it: an animation the Animation tab plays, the tail it hasn't skipped
  const auto notices = session.takeNotices();
  ASSERT_EQ(notices.size(), 1u);
  EXPECT_EQ(notices[0].about, Session::Notice::About::PosePreset);
  EXPECT_EQ(notices[0].text,
            "Applied Wave at its last frame. It's an animation (1.0 s): the Animation tab plays it. 1 of its controls "
            "aren't on this figure and were skipped.");
  EXPECT_TRUE(session.takeErrors().empty());
}

TEST(SessionPose, AClickWhilePosingPicksTheBoneUnderIt) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  // by the arm's far end
  display.picked = {.hit = true, .prop = id, .node = 0, .position = glm::vec3(1.9f, 0.0f, 0.9f)};
  session.pickAt({0.5f, 0.5f});
  ASSERT_TRUE(ui.runNext());
  EXPECT_EQ(session.selected(), id);
  EXPECT_FALSE(session.selectedBone());  // not posing: the figure whole

  session.setPosing(true);
  session.setSelected(0);
  session.pickAt({0.5f, 0.5f});
  ASSERT_TRUE(ui.runNext());  // the pick, which looks for the bone on the shaper
  ASSERT_TRUE(ui.runNext());  // and the bone it found
  EXPECT_EQ(session.selected(), id);
  ASSERT_TRUE(session.selectedBone());
  EXPECT_EQ(*session.selectedBone(), boneIndex(session, id, "arm"));
  // nothing under it: nothing selected
  display.picked = {};
  session.pickAt({0.5f, 0.5f});
  ASSERT_TRUE(ui.runNext());
  EXPECT_EQ(session.selected(), 0u);
  EXPECT_FALSE(session.selectedBone());
}

TEST(SessionPose, TheGizmosRingsTurnTheBoneADragOneStep) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  // drawn only while posing, with a bone picked: at its joint, a ring a channel it turns
  session.selectBone(id, boneIndex(session, id, "arm"));
  EXPECT_TRUE(display.gizmos.empty());
  session.setPosing(true);
  ASSERT_FALSE(display.gizmos.empty());
  const fv::scene::Gizmo gizmo = display.gizmos.back();
  ASSERT_TRUE(gizmo.shown);
  ASSERT_EQ(gizmo.handles.size(), 3u);
  EXPECT_NEAR(glm::distance(gizmo.center, glm::vec3(1.0f, 0.0f, 0.0f)), 0.0f, 1e-5f);
  // the bend's ring about the joint's z (its order's outermost: the world's, the figure standing straight)
  EXPECT_NEAR(glm::distance(gizmo.handles[2].axis, glm::vec3(0.0f, 0.0f, 1.0f)), 0.0f, 1e-5f);

  // the pointer over it lights it; a press on it takes it
  const glm::vec2 start = onRing(session, gizmo, 2, 0.3f);
  EXPECT_TRUE(session.hoverGizmo(start));
  EXPECT_TRUE(display.gizmos.back().handles[2].lit);
  EXPECT_FALSE(session.pressGizmo({0.01f, 0.01f}));
  ASSERT_TRUE(session.pressGizmo(start));
  // a quarter turn round it, in two steps: the bend, one undo step
  session.dragGizmo(onRing(session, gizmo, 2, 0.3f + 0.25f * std::numbers::pi_v<float>));
  session.dragGizmo(onRing(session, gizmo, 2, 0.3f + 0.5f * std::numbers::pi_v<float>));
  EXPECT_NEAR(poseOf(session, id, "arm", Motion::Rotation, 2), 90.0f, 0.5f);
  ASSERT_TRUE(display.gizmos.back().arc);
  EXPECT_NEAR(display.gizmos.back().arc->angle, 0.5f * std::numbers::pi_v<float>, 0.01f);
  session.releaseGizmo();
  EXPECT_FALSE(display.gizmos.back().arc);
  EXPECT_EQ(session.history().undoLabel(), "Turn Arm");
  settle(session, display, ui);
  session.undo();
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 0.0f);
  settle(session, display, ui);

  // snapped: in whole steps from where it started, and within its limits
  session.setGizmoOptions({.snap = true, .rotateStep = 15.0f});
  ASSERT_TRUE(session.pressGizmo(start));
  session.dragGizmo(onRing(session, gizmo, 2, 0.3f + glm::radians(50.0f)));
  EXPECT_NEAR(poseOf(session, id, "arm", Motion::Rotation, 2), 45.0f, 1e-3f);
  session.dragGizmo(onRing(session, gizmo, 2, 0.3f - glm::radians(40.0f)));
  EXPECT_NEAR(poseOf(session, id, "arm", Motion::Rotation, 2), -20.0f, 1e-3f);
  session.releaseGizmo();

  // not posing: no gizmo
  session.setPosing(false);
  EXPECT_FALSE(display.gizmos.back().shown);
  EXPECT_FALSE(session.pressGizmo(start));
}

TEST(SessionPose, TheEyesTurnToLookAtTheCamera) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  session.aimEyes(id);
  EXPECT_EQ(session.history().undoLabel(), "Eyes on camera");
  settle(session, display, ui);
  const fv::doc::Prop&     prop  = propOf(session, id);
  const fv::daz::PoseBone& eye   = *prop.figure->poseRig().find("l_eye");
  const auto               frame = fv::session::boneFrame(*session.document().scene, prop, eye);
  ASSERT_TRUE(frame);
  const glm::vec3 gaze =
      frame->parent * fv::daz::poseTurn(frame->orientation, frame->order, frame->rotation) * glm::vec3(0, 0, 1);
  const glm::vec3 toCamera = glm::normalize(session.document().stage.view.eye - frame->joint);
  EXPECT_GT(glm::dot(gaze, toCamera), 0.999f);
}

TEST(SessionPose, AClicksBoneLandsOnlyIfNothingWasChosenSince) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  session.setPosing(true);
  display.picked = {.hit = true, .prop = id, .node = 0, .position = glm::vec3(1.9f, 0.0f, 0.9f)};
  // Esc while the bone is looked for: the bone found doesn't select it again
  session.pickAt({0.5f, 0.5f});
  ASSERT_TRUE(ui.runNext());  // the pick, which looks for the bone on a worker
  session.setSelected(0);
  ASSERT_TRUE(ui.runNext());  // the bone it found, dropped
  EXPECT_EQ(session.selected(), 0u);
  EXPECT_FALSE(session.selectedBone());
  // a bone chosen in the list meanwhile stays the one chosen
  session.pickAt({0.5f, 0.5f});
  ASSERT_TRUE(ui.runNext());
  session.selectBone(id, boneIndex(session, id, "l_eye"));
  ASSERT_TRUE(ui.runNext());
  EXPECT_EQ(session.selectedBone(), boneIndex(session, id, "l_eye"));
  // posing stopped meanwhile: nothing
  session.setSelected(0);
  session.pickAt({0.5f, 0.5f});
  ASSERT_TRUE(ui.runNext());
  session.setPosing(false);
  ASSERT_TRUE(ui.runNext());
  EXPECT_EQ(session.selected(), 0u);
}

TEST(SessionPose, AWorldRingsDragStartsFromThePoseAnEditLeftNotTheLastReshapes) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  session.selectBone(id, boneIndex(session, id, "arm"));
  session.setGizmoOptions({.world = true});
  session.setPosing(true);
  // the arm bent, its reshape still on its way: a press on a world ring and no turn leaves the bend
  session.setPose(id, std::vector<PoseValue>{{.bone = "arm", .motion = Motion::Rotation, .axis = 2, .value = 60.0f}}, "Set Arm Bend");
  ASSERT_TRUE(session.sceneInfo().shaping);
  const fv::scene::Gizmo gizmo = display.gizmos.back();
  ASSERT_EQ(gizmo.handles.size(), 3u);
  const glm::vec2 start = onRing(session, gizmo, 2, 0.3f);
  ASSERT_TRUE(session.pressGizmo(start));
  session.dragGizmo(start);
  session.releaseGizmo();
  EXPECT_NEAR(poseOf(session, id, "arm", Motion::Rotation, 2), 60.0f, 1e-2f);
  settle(session, display, ui);
}

TEST(SessionPose, AMovePlanesDragMovesTheBoneAcrossIt) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  // the figure's own bone moves along all three axes: an arrow each, and a plane across each two
  session.selectBone(id, boneIndex(session, id, "Fig"));
  session.setPosing(true);
  const fv::scene::Gizmo  gizmo  = display.gizmos.back();
  uint32_t                planes = 0;
  std::optional<uint32_t> xy;
  for(uint32_t h = 0; h < gizmo.handles.size(); ++h)
    if(gizmo.handles[h].kind == fv::scene::Gizmo::Handle::Kind::Plane) {
      ++planes;
      if(glm::distance(gizmo.handles[h].axis, glm::vec3(1, 0, 0)) < 1e-5f
         && glm::distance(gizmo.handles[h].across, glm::vec3(0, 1, 0)) < 1e-5f)
        xy = h;
    }
  EXPECT_EQ(planes, 3u);
  ASSERT_TRUE(xy);
  // a press in the middle of its XY square, then across it 10 cm right and 5 cm up: one drag, both moves
  const fv::scene::RayFrame ray    = viewRay(session);
  const float               radius = gizmo.radius * fv::scene::worldPerHeight(ray, gizmo.center);
  const glm::vec3           middle =
      gizmo.center + radius * fv::scene::Gizmo::kPlaneOffset * (gizmo.handles[*xy].axis + gizmo.handles[*xy].across);
  const auto shareAt = [&](const glm::vec3& point) {
    const auto pixel = fv::scene::projectToPicture(ray, {800.0f, 600.0f}, point);
    EXPECT_TRUE(pixel);
    return pixel.value_or(glm::vec2(0.0f)) / glm::vec2(800.0f, 600.0f);
  };
  ASSERT_TRUE(session.hoverGizmo(shareAt(middle)));
  EXPECT_TRUE(display.gizmos.back().handles[*xy].lit);
  ASSERT_TRUE(session.pressGizmo(shareAt(middle)));
  session.dragGizmo(shareAt(middle + glm::vec3(0.1f, 0.05f, 0.0f)));
  session.releaseGizmo();
  EXPECT_NEAR(poseOf(session, id, "Fig", Motion::Translation, 0), 10.0f, 0.05f);
  EXPECT_NEAR(poseOf(session, id, "Fig", Motion::Translation, 1), 5.0f, 0.05f);
  EXPECT_FLOAT_EQ(poseOf(session, id, "Fig", Motion::Translation, 2), 0.0f);
  EXPECT_EQ(session.history().undoLabel(), "Move Fig");
  settle(session, display, ui);
}

TEST(SessionPose, APosePresetIsReadFromAContentFolderOfItsOwn) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  // another library, not set up as one: a pose preset under it, its data folder beside
  const std::filesystem::path other = folder() / "elsewhere" / testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::create_directories(other / "data");
  std::filesystem::create_directories(other / "Poses");
  std::ofstream(other / "Poses" / "Lift.duf", std::ios::binary)
      << R"({"asset_info": {"type": "preset_pose"}, "scene": {"animations": [{"url": "name://@selection/arm:?rotation/z/value", "keys": [[0, 45]]}]}})";
  // not in the library: an error
  session.applyPosePreset(id, "Poses/Lift.duf");
  settle(session, display, ui);
  EXPECT_FALSE(session.takeErrors().empty());
  // read from the folder it is in
  session.applyPosePreset(id, "Poses/Lift.duf", other);
  settle(session, display, ui);
  EXPECT_TRUE(session.takeErrors().empty());
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 45.0f);
}
