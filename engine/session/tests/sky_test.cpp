// The light round the scene as undo steps (session/session_sky.cpp): a lighting edit a step, a drag of
// one control one step, an undo putting the stage's light back and the display drawing it, and the
// physical sky's clock following the sun
#include "engine/scene/sun_path.hpp"
#include "engine/session/session.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>

using fv::scene::Surroundings;
using fv::session::Display;
using fv::session::Session;
using Merge  = fv::doc::History::Merge;
using Source = fv::scene::Environment::Source;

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

struct FakeDisplay : Display {
  std::vector<fv::scene::Stage>           stages;
  std::vector<std::function<void(Built)>> built;
  void                                    setStage(const fv::scene::Stage& stage) override { stages.push_back(stage); }
  void                                    setFraming(const fv::scene::Framing&) override {}
  void setScene(std::shared_ptr<const fv::scene::RenderScene>, const fv::scene::Bounds&, std::function<void(Built)> done) override {
    built.push_back(std::move(done));
  }
  void setEnvironmentImage(std::shared_ptr<const fv::scene::EnvironmentImage>, std::function<void(std::string)>) override {}
};

// a folder of the test's own: ctest runs each test in a process of its own, side by side
std::filesystem::path folder() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_session_sky"
                                     / testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::create_directories(path);
  return path;
}

// A scene file of a triangle under the physical sky at dusk
std::filesystem::path writeDusk() {
  const float positions[] = {0, 0, 0, 1, 0, 0, 0, 2, 0};
  std::ofstream(folder() / "triangle.bin", std::ios::binary).write(reinterpret_cast<const char*>(positions), sizeof(positions));
  std::ofstream(folder() / "triangle.gltf", std::ios::binary) << R"({"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}], "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
  "buffers": [{"uri": "triangle.bin", "byteLength": 36}], "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 2, 0]}]})";
  std::ofstream(folder() / "dusk.fvscene", std::ios::binary)
      << R"({"version": 3, "props": [{"id": "p:1", "kind": "model", "name": "Triangle", "parent": null, "visible": true,
     "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "s": [1, 1, 1]}, "source": {"path": ")"
      << (folder() / "triangle.gltf").generic_string() << R"(", "format": "gltf"}}],
  "lighting": {"envSource": "sky", "sunAzimuth": 30, "sunElevation": 5, "sunTime": null, "sunSeason": "summer",
               "cloudCoverage": 0.5}})";
  return folder() / "dusk.fvscene";
}

// Opens `path` and runs the UI's jobs until its scene is drawn
void open(Session& session, FakeDisplay& display, UiQueue& ui, const std::filesystem::path& path) {
  session.open(path);
  while(display.built.empty())
    ASSERT_TRUE(ui.runNext());
  display.built.back()({});
  ASSERT_TRUE(ui.runNext());
}
}  // namespace

TEST(SessionSky, ALightingEditIsAStepAnUndoPutsTheLightBack) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  open(session, display, ui, writeDusk());
  const Surroundings opened = session.document().stage.surroundings;
  EXPECT_EQ(opened.environment.source, Source::Sky);
  EXPECT_FALSE(session.history().canUndo());
  EXPECT_FALSE(session.modified());

  Surroundings lit        = opened;
  lit.sky.clouds.coverage = 0.9f;
  lit.sky.visibilityKm    = 8.0f;
  session.setSurroundings(lit);
  EXPECT_EQ(session.history().undoLabel(), "Lighting");
  EXPECT_EQ(session.document().stage.surroundings.sky.clouds.coverage, 0.9f);
  EXPECT_EQ(display.stages.back().surroundings.sky.visibilityKm, 8.0f);
  EXPECT_TRUE(session.modified());

  session.undo();
  EXPECT_EQ(session.document().stage.surroundings, opened);
  EXPECT_EQ(display.stages.back().surroundings, opened);
  EXPECT_FALSE(session.modified());  // back where it was saved
  session.redo();
  EXPECT_EQ(session.document().stage.surroundings.sky.clouds.coverage, 0.9f);
  EXPECT_EQ(display.stages.back().surroundings.sky.clouds.coverage, 0.9f);
  // nothing changed: no step
  session.setSurroundings(session.document().stage.surroundings);
  session.undo();
  EXPECT_EQ(session.document().stage.surroundings, opened);
}

TEST(SessionSky, ADragOfOneControlIsOneStepHoweverLongItPauses) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  open(session, display, ui, writeDusk());
  const Surroundings opened = session.document().stage.surroundings;
  Surroundings       s      = opened;
  for(int step = 1; step <= 5; ++step) {
    s.sun.azimuthDeg = 30.0f + 10.0f * step;
    session.setSurroundings(s, "light #1", Merge::Gesture);
  }
  // then another gesture
  s.sky.moonPhase = 0.25f;
  session.setSurroundings(s, "light #2", Merge::Gesture);
  session.undo();
  EXPECT_EQ(session.document().stage.surroundings.sun.azimuthDeg, 80.0f);
  EXPECT_EQ(session.document().stage.surroundings.sky.moonPhase, opened.sky.moonPhase);
  session.undo();
  EXPECT_EQ(session.document().stage.surroundings.sun.azimuthDeg, opened.sun.azimuthDeg);
  EXPECT_FALSE(session.history().canUndo());
}

TEST(SessionSky, LightingAndPropEditsUndoInTheirOrder) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  open(session, display, ui, writeDusk());
  const Surroundings opened = session.document().stage.surroundings;
  const uint32_t     prop   = session.document().scene->props.front().id;

  Surroundings lit  = opened;
  lit.sun.intensity = 4.0f;
  session.setSurroundings(lit);
  session.setShown(prop, false);
  lit.sky.night = false;
  session.setSurroundings(lit);

  session.undo();  // the night sky back
  EXPECT_TRUE(session.document().stage.surroundings.sky.night);
  EXPECT_FALSE(session.document().scene->props.front().shown);
  session.undo();  // the prop shown again, the light as it was then
  EXPECT_TRUE(session.document().scene->props.front().shown);
  EXPECT_EQ(session.document().stage.surroundings.sun.intensity, 4.0f);
  session.undo();
  EXPECT_EQ(session.document().stage.surroundings, opened);
}

TEST(SessionSky, UnderThePhysicalSkyTheClockFollowsTheSun) {
  FakeDisplay  display;
  UiQueue      ui;
  Session      session(display, ui.poster());
  Surroundings s;
  s.environment.source = Source::Sky;
  fv::scene::putSunAt(s.sun, s.sky, 9.0, fv::scene::Season::Summer);
  session.setSurroundings(s);
  EXPECT_EQ(session.document().stage.surroundings.sky.hour, 9.0f);
  // the elevation dragged: the hour that height comes at, the same side of noon
  s.sun.elevationDeg = 30.0f;
  session.setSurroundings(s);
  ASSERT_TRUE(session.document().stage.surroundings.sky.hour);
  EXPECT_NEAR(*session.document().stage.surroundings.sky.hour, 7.313515f, 1e-4f);
  // higher than the season takes it: no hour
  s.sun.elevationDeg = 85.0f;
  session.setSurroundings(s);
  EXPECT_FALSE(session.document().stage.surroundings.sky.hour);
}
