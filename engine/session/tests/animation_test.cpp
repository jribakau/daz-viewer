// The session's timeline: a glTF's clip played, sought and stopped as no undo step; the user's keys set,
// auto-keyed, moved and undone; a DAZ animation put on a figure, held from the Library at its end, its
// figure put back at rest and taken off; all of it saved and read back
#include "engine/session/session.hpp"

#include "engine/daz/editable.hpp"
#include "engine/daz/pose.hpp"
#include "engine/daz/pose_clip.hpp"
#include "engine/io/scene_animation.hpp"
#include "engine/io/scene_file.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>

using fv::daz::Motion;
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
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_session_animation"
                                     / testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::create_directories(path);
  return path;
}

// Runs what the session hands back, the display building each scene it is asked for, until nothing is
// on its way
void settle(Session& session, FakeDisplay& display, UiQueue& ui) {
  for(int jobs = 0; jobs < 200; ++jobs) {
    for(FakeDisplay::Asked& asked : display.scenes)
      if(asked.done)
        std::exchange(asked.done, nullptr)({.triangles = asked.scene->placedTriangleCount()});
    if(!session.sceneInfo().loading)
      return;
    ASSERT_TRUE(ui.runNext());
  }
  FAIL() << "the session never settled";
}

template <typename T>
void append(std::string& bytes, std::initializer_list<T> values) {
  for(const T v : values) {
    char raw[sizeof(T)];
    std::memcpy(raw, &v, sizeof(T));
    bytes.append(raw, sizeof(T));
  }
}

// A triangle whose node slides 2 m along x over two seconds (its first clip, "Slide") or rises a metre over
// one ("Rise")
std::filesystem::path writeSlide() {
  std::string bin;
  append<float>(bin, {0, 0, 0, 1, 0, 0, 0, 1, 0});  // 0: positions, 36 bytes
  append<float>(bin, {0, 2});                       // 36: the slide's times
  append<float>(bin, {0, 0, 0, 2, 0, 0});           // 44: its moves
  append<float>(bin, {0, 1});                       // 68: the rise's times
  append<float>(bin, {0, 0, 0, 0, 1, 0});           // 76: its moves, 100 bytes in all
  std::ofstream(folder() / "slide.bin", std::ios::binary) << bin;
  std::ofstream(folder() / "slide.gltf", std::ios::binary) << R"({"asset": {"version": "2.0"}, "scene": 0,
  "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}], "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
  "buffers": [{"uri": "slide.bin", "byteLength": 100}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}, {"buffer": 0, "byteOffset": 36, "byteLength": 8},
                  {"buffer": 0, "byteOffset": 44, "byteLength": 24}, {"buffer": 0, "byteOffset": 68, "byteLength": 8},
                  {"buffer": 0, "byteOffset": 76, "byteLength": 24}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
                {"bufferView": 1, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [0], "max": [2]},
                {"bufferView": 2, "componentType": 5126, "count": 2, "type": "VEC3"},
                {"bufferView": 3, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [0], "max": [1]},
                {"bufferView": 4, "componentType": 5126, "count": 2, "type": "VEC3"}],
  "animations": [{"name": "Slide", "samplers": [{"input": 1, "output": 2}], "channels": [{"sampler": 0, "target": {"node": 0, "path": "translation"}}]},
                 {"name": "Rise", "samplers": [{"input": 3, "output": 4}], "channels": [{"sampler": 0, "target": {"node": 0, "path": "translation"}}]}]})";
  return folder() / "slide.gltf";
}

// Where prop `id`'s model's node 0 stands in it
glm::vec3 nodeAt(const Session& session, uint32_t id) {
  const fv::doc::Prop& prop = *session.document().scene->find(id);
  return prop.pose.empty() ? glm::vec3(prop.model->nodes[0].local[3]) : glm::vec3(prop.pose[0][3]);
}

// A content library of a figure lying on the floor with an arm that bends within limits, and a DAZ
// animation that bends it up and down again over two seconds and lifts the figure
std::filesystem::path writeFigureLibrary() {
  const std::filesystem::path library = folder() / "library";
  const auto                  put     = [&](const std::string& file, const std::string& text) {
    std::filesystem::create_directories((library / file).parent_path());
    std::ofstream(library / file, std::ios::binary) << text;
  };
  put("data/fig/fig.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 6, "values": [[0, 0, 0], [100, 0, 0], [200, 0, 0], [0, 0, 100], [100, 0, 100], [200, 0, 100]]},
      "polygon_material_groups": {"count": 1, "values": ["Skin"]},
      "polylist": {"count": 2, "values": [[0, 0, 0, 3, 4, 1], [0, 0, 1, 4, 5, 2]]}}],
    "node_library": [{"id": "Fig", "type": "figure"},
      {"id": "arm", "type": "bone", "label": "Arm", "parent": "#Fig", "rotation_order": "XYZ", "center_point": [{"id": "x", "value": 100}],
       "rotation": [{"id": "z", "label": "Bend", "min": -20, "max": 120, "clamped": true}],
       "translation": [{"id": "x", "locked": true}, {"id": "y", "locked": true}, {"id": "z", "locked": true}]}],
    "modifier_library": [{"id": "SkinBinding", "skin": {"geometry": "#body", "joints": [
      {"id": "Fig", "node": "#Fig", "node_weights": {"values": [[0, 1], [3, 1]]}},
      {"id": "arm", "node": "#arm", "node_weights": {"values": [[1, 1], [4, 1], [2, 1], [5, 1]]}}]}}]})");
  put("People/Fig.duf", R"({"asset_info": {"type": "figure"}, "scene": {
    "nodes": [{"id": "Fig", "url": "/data/fig/fig.dsf#Fig", "geometries": [{"id": "Fig-1", "url": "/data/fig/fig.dsf#body"}]}],
    "modifiers": [{"id": "SkinBinding", "url": "/data/fig/fig.dsf#SkinBinding"}]}})");
  put("Animations/Wave.duf", R"({"asset_info": {"type": "preset_pose"}, "scene": {"animations": [
    {"url": "name://@selection/arm:?rotation/z/value", "keys": [[0, 0], [1, 60], [2, 30]]},
    {"url": "name://@selection:?translation/y/value", "keys": [[0, 0], [2, 20]]}]}})");
  put("Poses/Still.duf", R"({"asset_info": {"type": "preset_pose"}, "scene": {"animations": [
    {"url": "name://@selection/arm:?rotation/z/value", "keys": [[0, 45]]}]}})");
  put("Animations/Bend.duf", R"({"asset_info": {"type": "preset_pose"}, "scene": {"animations": [
    {"url": "name://@selection/arm:?rotation/z/value", "keys": [[0, 0], [1, 90]]}]}})");
  return library;
}

uint32_t addFigure(Session& session, FakeDisplay& display, UiQueue& ui, const std::filesystem::path& library) {
  session.setContentLibrary({library});
  session.setViewSize(800, 600);
  session.addDazAsset("People/Fig.duf", "character");
  settle(session, display, ui);
  return session.document().scene->props.empty() ? 0 : session.document().scene->props[0].id;
}

// Where figure `id`'s pose sets `bone`'s channel, its files' value without one
float poseOf(const Session& session, uint32_t id, std::string_view bone, Motion motion, int axis) {
  const fv::doc::Prop&     prop = *session.document().scene->find(id);
  const fv::daz::PoseBone* b    = prop.figure->poseRig().find(bone);
  const fv::daz::PoseAxis* a    = b ? b->find(motion, axis) : nullptr;
  return a ? fv::daz::poseValueOf(*prop.shaping, *b, *a) : 0.0f;
}
}  // namespace

TEST(SessionAnimation, AModelsFirstClipShowsAndASeekOrRestPoseIsNoUndoStepNorAChange) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.open(writeSlide());
  settle(session, display, ui);
  ASSERT_EQ(session.document().scene->props.size(), 1u);
  const uint32_t id = session.document().scene->props[0].id;
  EXPECT_TRUE(session.playback().shown);
  EXPECT_FALSE(session.playback().playing);  // the app's choice, which a test leaves off
  EXPECT_FLOAT_EQ(session.timelineEnd(), 2.0f);
  EXPECT_NEAR(nodeAt(session, id).x, 0.0f, 1e-5f);

  session.seek(1.5f);
  settle(session, display, ui);
  EXPECT_NEAR(nodeAt(session, id).x, 1.5f, 1e-5f);
  EXPECT_FALSE(session.history().canUndo());
  EXPECT_FALSE(session.modified());
  EXPECT_TRUE(session.frameDrawn());
  session.seek(9.0f);  // held at the end
  EXPECT_FLOAT_EQ(session.playback().time, 2.0f);

  // a frame on at 30 fps, and back again past the start
  session.stepFrames(-1);
  EXPECT_NEAR(session.playback().time, 59.0f / 30.0f, 1e-5f);
  session.stepFrames(-100);
  EXPECT_FLOAT_EQ(session.playback().time, 0.0f);

  // another clip (the old app's anim.select): no undo step, nor a change, and its pose shown; an edit
  // made before it, undone, doesn't take it back
  session.seek(0.5f);
  fv::scene::Transform aside;
  aside.translation = glm::vec3(0, 0, 3);
  session.setPlacement(id, aside);
  ASSERT_TRUE(session.history().canUndo());
  session.setClip(id, 1);
  settle(session, display, ui);
  EXPECT_EQ(session.history().undoLabel(), "Place slide.gltf");
  EXPECT_FLOAT_EQ(session.timelineEnd(), 1.0f);
  EXPECT_NEAR(nodeAt(session, id).y, 0.5f, 1e-5f);
  session.undo();
  settle(session, display, ui);
  EXPECT_FALSE(session.modified());
  EXPECT_NEAR(nodeAt(session, id).y, 0.5f, 1e-5f);  // the rise still, at the time shown
  session.setClip(id, 0);
  EXPECT_FALSE(session.history().canUndo());
  EXPECT_NEAR(nodeAt(session, id).x, 0.5f, 1e-5f);  // the slide
  // at rest: the model's own pose, and nothing shown at a time until it plays or is sought
  session.restPose();
  settle(session, display, ui);
  EXPECT_FALSE(session.playback().shown);
  EXPECT_TRUE(session.document().scene->props[0].pose.empty());
  session.setClip(id, fv::doc::kNoClip);
  EXPECT_FALSE(session.animated());
  EXPECT_FLOAT_EQ(session.timelineEnd(), session.playback().length);  // room to key
}

TEST(SessionAnimation, PlayingFramesShownWhileOneIsBuiltCoalesceAndItStopsAtTheEndUnlessItLoops) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.open(writeSlide());
  settle(session, display, ui);
  session.setPlaybackOptions(1.0f, false, 30.0f);
  session.play();
  EXPECT_TRUE(session.playback().playing);
  const uint64_t drawn = session.sceneInfo().drawn;
  // three frames while the first is on its way: it is drawn, then the newest, the one between never
  for(int frame = 0; frame < 3; ++frame) {
    std::this_thread::sleep_for(20ms);
    session.tickAnimation();
  }
  EXPECT_GT(session.playback().time, 0.0f);
  EXPECT_FALSE(session.frameDrawn());
  settle(session, display, ui);
  EXPECT_EQ(session.sceneInfo().drawn, drawn + 2);
  EXPECT_TRUE(session.frameDrawn());
  EXPECT_NEAR(nodeAt(session, session.document().scene->props[0].id).x, session.playback().time, 1e-5f);
  // at most a quarter of a second a frame, at 40 times real time: past the end it stops there
  session.setPlaybackOptions(40.0f, false, 30.0f);
  std::this_thread::sleep_for(20ms);
  for(int frame = 0; frame < 10 && session.playback().playing; ++frame) {
    std::this_thread::sleep_for(10ms);
    session.tickAnimation();
    settle(session, display, ui);
  }
  EXPECT_FALSE(session.playback().playing);
  EXPECT_FLOAT_EQ(session.playback().time, 2.0f);
  // played again from its end, it starts over; looping, it goes round
  session.setPlaybackOptions(40.0f, true, 30.0f);
  session.play();
  EXPECT_TRUE(session.playback().playing);
  for(int frame = 0; frame < 5; ++frame) {
    std::this_thread::sleep_for(10ms);
    session.tickAnimation();
    settle(session, display, ui);
  }
  EXPECT_TRUE(session.playback().playing);
  EXPECT_LT(session.playback().time, 2.0f);
  session.pause();
  EXPECT_FALSE(session.playback().playing);
}

TEST(SessionAnimation, KeysPlaceAPropBetweenThemAndAnEditOfAKeyedPropKeysItInTheSameStep) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.open(writeSlide());
  settle(session, display, ui);
  const uint32_t id = session.document().scene->props[0].id;
  session.setClip(id, fv::doc::kNoClip);  // only its keys move it
  session.seek(0.0f);
  session.setKey(id);
  EXPECT_EQ(session.history().undoLabel(), "Key slide.gltf");
  EXPECT_FLOAT_EQ(session.timelineEnd(), session.playback().length);  // one key at 0, and room to key past it

  // a second on, the prop moved: keyed there in the move's own step
  session.seek(1.0f);
  fv::scene::Transform there;
  there.translation = glm::vec3(0, 0, 4);
  session.setPlacement(id, there);
  EXPECT_EQ(session.history().undoLabel(), "Place slide.gltf");
  const fv::doc::Prop* prop = session.document().scene->find(id);
  ASSERT_TRUE(prop->animation);
  EXPECT_EQ(prop->animation->keys.times(), (std::vector<float>{0.0f, 1.0f}));
  session.seek(0.5f);
  EXPECT_NEAR(session.document().scene->find(id)->placement.translation.z, 2.0f, 1e-5f);
  EXPECT_FALSE(session.history().canRedo());

  // moved from 1 to 2: halfway there at 1; taken off at 2: where the key at 0 stands it
  session.moveKey(id, 1.0f, 2.0f);
  session.seek(1.0f);
  EXPECT_NEAR(session.document().scene->find(id)->placement.translation.z, 2.0f, 1e-5f);
  session.deleteKey(id, 2.0f);
  EXPECT_NEAR(session.document().scene->find(id)->placement.translation.z, 0.0f, 1e-5f);
  // undone, the key is back and the prop where it puts it at the time shown
  session.undo();
  EXPECT_NEAR(session.document().scene->find(id)->placement.translation.z, 2.0f, 1e-5f);
  // with auto-key off, a move is the prop's own until the timeline moves it again
  session.setAutoKey(false);
  fv::scene::Transform aside;
  aside.translation = glm::vec3(5, 0, 0);
  session.setPlacement(id, aside);
  EXPECT_EQ(session.document().scene->find(id)->animation->keys.times().size(), 2u);
  session.clearKeys(id);
  EXPECT_TRUE(session.document().scene->find(id)->animation->keys.empty());
  settle(session, display, ui);
}

TEST(SessionAnimation, ADazAnimationPlaysOnItsFigureRestsItInThePoseItFoundAndComesOffAsAStep) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  ASSERT_NE(id, 0u);
  // posed first: where the animation found it, which Rest pose puts back
  session.setPose(id, std::vector<fv::daz::PoseValue>{{.bone = "arm", .motion = Motion::Rotation, .axis = 2, .value = 10.0f}}, "Bend");
  settle(session, display, ui);

  session.openAnimation(id, "Animations/Wave.duf");
  settle(session, display, ui);
  EXPECT_EQ(session.history().undoLabel(), "Put Wave on Fig");
  const fv::doc::Prop* prop = session.document().scene->find(id);
  ASSERT_TRUE(prop->animation && prop->animation->figure);
  EXPECT_EQ(prop->animation->figure->asset, "Animations/Wave.duf");
  EXPECT_FLOAT_EQ(prop->animation->figure->duration, 2.0f);
  EXPECT_TRUE(session.playback().playing);
  const auto notices = session.takeNotices();
  ASSERT_FALSE(notices.empty());
  EXPECT_NE(notices.back().text.find("Playing Wave on Fig (2.0 s)"), std::string::npos) << notices.back().text;

  // playing, a frame waits for the figure's reshape of the one before
  std::this_thread::sleep_for(20ms);
  session.tickAnimation();
  const float shown = session.playback().time;
  EXPECT_GT(shown, 0.0f);
  EXPECT_TRUE(session.sceneInfo().shaping);
  std::this_thread::sleep_for(20ms);
  session.tickAnimation();
  EXPECT_FLOAT_EQ(session.playback().time, shown);
  settle(session, display, ui);

  session.seek(1.0f);
  settle(session, display, ui);
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 60.0f);
  EXPECT_FLOAT_EQ(poseOf(session, id, "Fig", Motion::Translation, 1), 10.0f);
  EXPECT_TRUE(session.frameDrawn());
  session.restPose();
  settle(session, display, ui);
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 10.0f);
  EXPECT_FLOAT_EQ(poseOf(session, id, "Fig", Motion::Translation, 1), 0.0f);

  session.seek(2.0f);
  session.removeAnimation(id);
  EXPECT_EQ(session.history().undoLabel(), "Take Wave off Fig");
  EXPECT_FALSE(session.document().scene->find(id)->animation);
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 10.0f);
  session.undo();
  EXPECT_TRUE(session.document().scene->find(id)->animation);
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 30.0f);  // as the timeline stands it at 2
  settle(session, display, ui);

  // a still pose isn't an animation to play
  session.openAnimation(id, "Poses/Still.duf");
  settle(session, display, ui);
  const auto errors = session.takeErrors();
  ASSERT_FALSE(errors.empty());
  EXPECT_NE(errors.back().find("still pose"), std::string::npos) << errors.back();
}

TEST(SessionAnimation, AnAnimatedPosePresetIsHeldAtItsEndAndASaveKeepsItAsTheOldAppDid) {
  const std::filesystem::path library = writeFigureLibrary();
  const std::filesystem::path path    = folder() / "held.fvscene";
  {
    FakeDisplay    display;
    UiQueue        ui;
    Session        session(display, ui.poster());
    const uint32_t id = addFigure(session, display, ui, library);
    session.applyPosePreset(id, "Animations/Wave.duf");
    settle(session, display, ui);
    EXPECT_EQ(session.history().undoLabel(), "Put Wave on Fig");
    EXPECT_FALSE(session.playback().playing);
    EXPECT_FLOAT_EQ(session.playback().time, 0.0f);  // the timeline stays: the animation has a time of its own
    EXPECT_FLOAT_EQ(session.document().scene->find(id)->animation->figure->time, 2.0f);
    EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 30.0f);  // its last frame
    EXPECT_FLOAT_EQ(poseOf(session, id, "Fig", Motion::Translation, 1), 20.0f);
    const auto notices = session.takeNotices();
    ASSERT_FALSE(notices.empty());
    EXPECT_EQ(notices.back().text, "Applied Wave to Fig at its last frame. It's an animation (2.0 s): the Animation tab plays it.");
    // a key of the figure's own place at 1 s, and the timeline there
    session.seek(1.0f);
    session.setKey(id);
    ASSERT_TRUE(session.save(path).empty());
  }
  // read back: the animation from its file again, where it was, what it found
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({library});
  session.setViewSize(800, 600);
  session.open(path);
  settle(session, display, ui);
  ASSERT_EQ(session.document().scene->props.size(), 1u);
  const fv::doc::Prop& prop = session.document().scene->props[0];  // of this version: gone once another is shown
  const uint32_t       id   = prop.id;
  ASSERT_TRUE(prop.animation && prop.animation->figure && prop.animation->figure->clip);
  EXPECT_EQ(prop.animation->figure->asset, "Animations/Wave.duf");
  EXPECT_EQ(prop.animation->keys.times(), std::vector<float>{1.0f});
  EXPECT_FLOAT_EQ(session.playback().time, 1.0f);
  EXPECT_FALSE(session.playback().playing);
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 60.0f);
  EXPECT_FALSE(session.modified());
  EXPECT_FALSE(session.history().canUndo());
  // at rest, the pose it found: the figure as it loaded
  session.restPose();
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 0.0f);
  settle(session, display, ui);
}

TEST(SessionAnimation, AnAnimationPutOnAFigureMovesNeitherTheTimelineNorAnotherPropNorKeysIt) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              a = addFigure(session, display, ui, library);
  session.addDazAsset("People/Fig.duf", "character");
  settle(session, display, ui);
  ASSERT_EQ(session.document().scene->props.size(), 2u);
  const uint32_t b = session.document().scene->props[1].id;
  // B holds Wave at its end, and is keyed where it stands at 0 and moved at 1 (auto-keyed)
  session.applyPosePreset(b, "Animations/Wave.duf");
  settle(session, display, ui);
  session.seek(0.0f);
  session.setKey(b);
  session.seek(1.0f);
  fv::scene::Transform there;
  there.translation = glm::vec3(3, 0, 0);
  session.setPlacement(b, there);
  settle(session, display, ui);
  const auto          keysOf = [&](uint32_t id) { return session.document().scene->find(id)->animation->keys; };
  const fv::doc::Keys before = keysOf(b);
  EXPECT_EQ(before.times(), (std::vector<float>{0.0f, 1.0f}));
  const float bArm = poseOf(session, b, "arm", Motion::Rotation, 2);
  EXPECT_FLOAT_EQ(bArm, 60.0f);  // Wave at 1 s

  // Bend held on A at its end: A alone moves, the timeline stays at 1, and B is keyed at nothing new
  session.applyPosePreset(a, "Animations/Bend.duf");
  settle(session, display, ui);
  EXPECT_EQ(session.history().undoLabel(), "Put Bend on Fig");
  EXPECT_FLOAT_EQ(session.playback().time, 1.0f);
  EXPECT_FLOAT_EQ(poseOf(session, a, "arm", Motion::Rotation, 2), 90.0f);
  EXPECT_EQ(keysOf(b), before);
  EXPECT_FLOAT_EQ(poseOf(session, b, "arm", Motion::Rotation, 2), bArm);
  EXPECT_FLOAT_EQ(session.document().scene->find(b)->animation->figure->time, 1.0f);
  EXPECT_FLOAT_EQ(session.document().scene->find(a)->animation->figure->time, 1.0f);  // Bend's end
}

TEST(SessionAnimation, AnotherAnimationPutOnTakesTheFirstOffItsChannelsBackWhereTheyStood) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  session.setPose(id, std::vector<fv::daz::PoseValue>{{.bone = "arm", .motion = Motion::Rotation, .axis = 2, .value = 10.0f}}, "Bend");
  session.applyPosePreset(id, "Animations/Wave.duf");
  settle(session, display, ui);
  EXPECT_FLOAT_EQ(poseOf(session, id, "Fig", Motion::Translation, 1), 20.0f);
  // Bend moves the arm alone: Wave's lift is put back, not left at Wave's end; what Bend found is the arm
  // as Wave found it
  session.applyPosePreset(id, "Animations/Bend.duf");
  settle(session, display, ui);
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 90.0f);
  EXPECT_FLOAT_EQ(poseOf(session, id, "Fig", Motion::Translation, 1), 0.0f);
  const fv::doc::FigureAnimation& bend = *session.document().scene->find(id)->animation->figure;
  EXPECT_EQ(bend.name, "Bend");
  ASSERT_EQ(bend.bonesBefore.size(), 1u);
  EXPECT_FLOAT_EQ(bend.bonesBefore[0].value, 10.0f);
  session.removeAnimation(id);
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 10.0f);
  EXPECT_FLOAT_EQ(poseOf(session, id, "Fig", Motion::Translation, 1), 0.0f);
  settle(session, display, ui);
}

TEST(SessionAnimation, AnUndoShowsTheTimelineAgainButLeavesWhatTheUserPosedOfAFigure) {
  const std::filesystem::path library = writeFigureLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  session.applyPosePreset(id, "Animations/Wave.duf");
  settle(session, display, ui);
  // the arm Wave moves, turned by hand; then another edit, undone, and the arm's turn undone and redone
  session.setPose(id, std::vector<fv::daz::PoseValue>{{.bone = "arm", .motion = Motion::Rotation, .axis = 2, .value = 50.0f}}, "Turn");
  fv::scene::Transform there;
  there.translation = glm::vec3(1, 0, 0);
  session.setPlacement(id, there);
  session.undo();
  settle(session, display, ui);
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 50.0f);
  session.undo();
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 30.0f);
  session.redo();
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 50.0f);
  // the timeline moved: the animation puts the arm where it has it then
  session.seek(1.0f);
  EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 60.0f);
  settle(session, display, ui);
}

TEST(SessionAnimation, ASaveWritesThePoseShownAgainstWhatTheFileHolds) {
  const std::filesystem::path library = writeFigureLibrary();
  const std::filesystem::path path    = folder() / "rested.fvscene";
  {
    FakeDisplay    display;
    UiQueue        ui;
    Session        session(display, ui.poster());
    const uint32_t id = addFigure(session, display, ui, library);
    session.setPose(id, std::vector<fv::daz::PoseValue>{{.bone = "arm", .motion = Motion::Rotation, .axis = 2, .value = 10.0f}}, "Bend");
    session.applyPosePreset(id, "Animations/Wave.duf");
    settle(session, display, ui);
    ASSERT_TRUE(session.save(path).empty());
  }
  {
    // opened at Wave's end; at rest (no change), then taken off (the pose as it is): saved, the pose the
    // user took it back to, not the file's
    FakeDisplay display;
    UiQueue     ui;
    Session     session(display, ui.poster());
    session.setContentLibrary({library});
    session.open(path);
    settle(session, display, ui);
    const uint32_t id = session.document().scene->props[0].id;
    EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 30.0f);
    session.restPose();
    EXPECT_FALSE(session.modified());
    session.removeAnimation(id);
    EXPECT_TRUE(session.modified());
    settle(session, display, ui);
    ASSERT_TRUE(session.save(path).empty());
  }
  const fv::io::SceneFile file = fv::io::readSceneFile(path);
  ASSERT_TRUE(file.ok()) << file.error;
  ASSERT_EQ(file.props.size(), 1u);
  EXPECT_FALSE(file.props[0].animation && file.props[0].animation->figure);
  const auto arm = std::ranges::find(file.props[0].pose, std::string("arm"), &fv::io::SceneProp::PoseValue::bone);
  ASSERT_NE(arm, file.props[0].pose.end());
  EXPECT_FLOAT_EQ(arm->value, 10.0f);
}

TEST(SessionAnimation, AHiddenFiguresAnimationIsKeptBySaveAndReadOnceItIsShown) {
  const std::filesystem::path library = writeFigureLibrary();
  const std::filesystem::path path    = folder() / "hidden.fvscene";
  const std::filesystem::path again   = folder() / "hidden-again.fvscene";
  {
    FakeDisplay    display;
    UiQueue        ui;
    Session        session(display, ui.poster());
    const uint32_t id = addFigure(session, display, ui, library);
    session.applyPosePreset(id, "Animations/Wave.duf");
    settle(session, display, ui);
    session.setShown(id, false);
    ASSERT_TRUE(session.save(path).empty());
  }
  const auto animationIn = [](const std::filesystem::path& file) -> std::optional<fv::io::SceneAnimation::Figure> {
    const fv::io::SceneFile read = fv::io::readSceneFile(file);
    if(!read.ok() || read.props.empty() || !read.props[0].animation || !read.props[0].animation->figure)
      return std::nullopt;
    return *read.props[0].animation->figure;
  };
  // opened with no library, and with one: the hidden figure isn't read, and a save keeps its animation as
  // it came
  for(const bool withLibrary : {false, true}) {
    FakeDisplay display;
    UiQueue     ui;
    Session     session(display, ui.poster());
    if(withLibrary)
      session.setContentLibrary({library});
    session.open(path);
    settle(session, display, ui);
    const uint32_t id = session.document().scene->props[0].id;
    ASSERT_TRUE(session.document().scene->find(id)->animation);
    EXPECT_FALSE(session.document().scene->find(id)->animation->figure->clip);
    EXPECT_TRUE(session.takeErrors().empty());
    ASSERT_TRUE(session.save(again).empty());
    const auto kept = animationIn(again);
    ASSERT_TRUE(kept);
    EXPECT_EQ(kept->asset, "Animations/Wave.duf");
    EXPECT_FLOAT_EQ(kept->time, 2.0f);
    if(!withLibrary)
      continue;
    // shown: read, its figure and then its animation
    session.setShown(id, true);
    settle(session, display, ui);
    const fv::doc::Prop& prop = *session.document().scene->find(id);
    ASSERT_TRUE(prop.figure && prop.animation && prop.animation->figure);
    EXPECT_TRUE(prop.animation->figure->clip);
    EXPECT_FLOAT_EQ(poseOf(session, id, "arm", Motion::Rotation, 2), 30.0f);
  }
}

TEST(SessionAnimation, AHiddenModelsClipIsKeptBySave) {
  const std::filesystem::path path = folder() / "clip.fvscene";
  {
    FakeDisplay display;
    UiQueue     ui;
    Session     session(display, ui.poster());
    session.open(writeSlide());
    settle(session, display, ui);
    const uint32_t id = session.document().scene->props[0].id;
    session.setClip(id, 1);
    session.setShown(id, false);
    ASSERT_TRUE(session.save(path).empty());
  }
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.open(path);
  settle(session, display, ui);
  EXPECT_FALSE(session.document().scene->props[0].model);  // hidden: not read
  ASSERT_TRUE(session.save(path).empty());
  const fv::io::SceneFile file = fv::io::readSceneFile(path);
  ASSERT_TRUE(file.ok() && file.props.size() == 1u && file.props[0].animation);
  EXPECT_EQ(file.props[0].animation->clip, 1);
}

TEST(SessionAnimation, AFrameThatCantBeBuiltStopsItPlaying) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.open(writeSlide());
  settle(session, display, ui);
  session.play();
  std::this_thread::sleep_for(20ms);
  session.tickAnimation();
  // the frame's build fails: it stops, said once, rather than failing again each frame
  for(int jobs = 0; jobs < 20 && !display.scenes.back().done; ++jobs)
    ASSERT_TRUE(ui.runNext());
  ASSERT_TRUE(display.scenes.back().done);
  std::exchange(display.scenes.back().done, nullptr)({.error = "there isn't the GPU memory"});
  for(int jobs = 0; jobs < 20 && session.playback().playing; ++jobs)
    ASSERT_TRUE(ui.runNext());
  EXPECT_FALSE(session.playback().playing);
  EXPECT_EQ(session.takeErrors().size(), 1u);
  settle(session, display, ui);
}

TEST(SessionAnimation, AVamClipOfTheOldAppsIsKeptAsItCameAndNoError) {
  const std::filesystem::path library = writeFigureLibrary();
  const std::filesystem::path path    = folder() / "vam.fvscene";
  {
    FakeDisplay display;
    UiQueue     ui;
    Session     session(display, ui.poster());
    ASSERT_NE(addFigure(session, display, ui, library), 0u);
    session.setPose(session.document().scene->props[0].id,
                    std::vector<fv::daz::PoseValue>{{.bone = "arm", .motion = Motion::Rotation, .axis = 2, .value = 10.0f}}, "Bend");
    settle(session, display, ui);
    ASSERT_TRUE(session.save(path).empty());
  }
  // the old app's record of a VaM Timeline clip played on the figure
  std::string text;
  {
    std::ifstream in(path, std::ios::binary);
    text.assign(std::istreambuf_iterator<char>(in), {});
  }
  const std::string figure = "\"figure\": {";
  const size_t      at     = text.find(figure);
  ASSERT_NE(at, std::string::npos) << text;
  text.insert(at + figure.size(), R"("animation": {"path": "C:/VaM/Saves/scene/Dance.json", "person": "Person", "clip": "Dance 1", )"
                                  R"("time": 1.5, "playing": true, "before": {"bones": {}, "dials": {}}}, )");
  std::ofstream(path, std::ios::binary) << text;

  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({library});
  session.open(path);
  settle(session, display, ui);
  EXPECT_TRUE(session.takeErrors().empty());
  const fv::doc::Prop& prop = session.document().scene->props[0];
  ASSERT_TRUE(prop.animation && prop.animation->figure);
  EXPECT_TRUE(prop.animation->figure->vam);
  EXPECT_EQ(prop.animation->figure->name, "Dance 1");
  EXPECT_FALSE(session.animated());
  ASSERT_TRUE(session.save(path).empty());
  std::ifstream     in(path, std::ios::binary);
  const std::string saved((std::istreambuf_iterator<char>(in)), {});
  EXPECT_NE(saved.find("\"person\": \"Person\""), std::string::npos) << saved;
  EXPECT_NE(saved.find("\"time\": 1.5"), std::string::npos);
  EXPECT_NE(saved.find("\"playing\": true"), std::string::npos);
}

TEST(SessionAnimation, AFiguresAnimationReadStoppedByAnOpenThatFailsIsReadAgain) {
  const std::filesystem::path library = writeFigureLibrary();
  const std::filesystem::path path    = folder() / "held.fvscene";
  {
    FakeDisplay    display;
    UiQueue        ui;
    Session        session(display, ui.poster());
    const uint32_t id = addFigure(session, display, ui, library);
    session.applyPosePreset(id, "Animations/Wave.duf");
    settle(session, display, ui);
    ASSERT_TRUE(session.save(path).empty());
  }
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({library});
  session.open(path);
  // opened, its animation's read asked for: then another file opened, which fails
  for(int jobs = 0; jobs < 50 && session.document().scene->props.empty(); ++jobs)
    ASSERT_TRUE(ui.runNext());
  ASSERT_EQ(session.document().scene->props.size(), 1u);
  session.open(folder() / "missing.fvscene");
  settle(session, display, ui);
  EXPECT_EQ(session.takeErrors().size(), 1u);
  const fv::doc::Prop& prop = session.document().scene->props[0];
  ASSERT_TRUE(prop.animation && prop.animation->figure);
  EXPECT_TRUE(prop.animation->figure->clip);
}
