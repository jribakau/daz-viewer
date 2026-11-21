// The session's selection: what a pick in the view selects, and what the display is told to outline
#include "engine/session/session.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <mutex>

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

// The viewport, as the session sees it: the scenes it was asked to build, the picks asked of it and
// what it was told to outline
struct FakeDisplay : Display {
  struct Asked {
    std::shared_ptr<const fv::scene::RenderScene> scene;
    std::function<void(Built)>                    done;
  };
  struct Picked {
    glm::vec2                 at;
    std::function<void(Pick)> done;
  };
  std::vector<Asked>    scenes;
  std::vector<Picked>   picks;
  std::vector<uint32_t> outlined;

  void setStage(const fv::scene::Stage&) override {}
  void setFraming(const fv::scene::Framing&) override {}
  void setScene(std::shared_ptr<const fv::scene::RenderScene> scene, const fv::scene::Bounds&, std::function<void(Built)> done) override {
    scenes.push_back({std::move(scene), std::move(done)});
  }
  void setEnvironmentImage(std::shared_ptr<const fv::scene::EnvironmentImage>, std::function<void(std::string)>) override {}
  void pick(glm::vec2 at, std::function<void(Pick)> done) override { picks.push_back({at, std::move(done)}); }
  void setSelection(uint32_t prop) override { outlined.push_back(prop); }
};

// One triangle, as a glTF file
std::filesystem::path writeTriangle() {
  const std::filesystem::path folder = std::filesystem::path(testing::TempDir()) / "fv_selection";
  std::filesystem::create_directories(folder);
  const float positions[] = {0, 0, 0, 1, 0, 0, 0, 2, 0};
  std::ofstream(folder / "triangle.bin", std::ios::binary).write(reinterpret_cast<const char*>(positions), sizeof(positions));
  std::ofstream(folder / "triangle.gltf", std::ios::binary) << R"({"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}], "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
  "buffers": [{"uri": "triangle.bin", "byteLength": 36}], "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 2, 0]}]})";
  return folder / "triangle.gltf";
}

// Opens the triangle and has the display build it
void openAndBuild(Session& session, FakeDisplay& display, UiQueue& ui) {
  session.open(writeTriangle());
  ASSERT_TRUE(ui.runNext());  // imported: the document's prop
  ASSERT_TRUE(ui.runNext());  // posed and placed: the display is asked to build it
  ASSERT_FALSE(display.scenes.empty());
  display.scenes.back().done({.triangles = 1});
  ASSERT_TRUE(ui.runNext());  // built and drawn
}

}  // namespace

TEST(SessionSelection, AClickOnAPictureHeldWhileASceneBuildsKeepsTheSelection) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndBuild(session, display, ui);
  const uint32_t id = session.document().scene->props.at(0).id;
  session.setSelected(id);
  const size_t outlines = display.outlined.size();

  session.pickAt({0.9f, 0.1f});
  ASSERT_EQ(display.picks.size(), 1u);
  display.picks[0].done({.held = true});  // nothing traced: the scene drawn went for another's build
  ASSERT_TRUE(ui.runNext());
  EXPECT_EQ(session.selected(), id);
  EXPECT_EQ(display.outlined.size(), outlines);
}

TEST(SessionSelection, APropsPlacementsCarryItsIdToTheDisplay) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndBuild(session, display, ui);
  const uint32_t id = session.document().scene->props.at(0).id;
  ASSERT_NE(id, 0u);
  const auto& drawn = *display.scenes.back().scene;
  ASSERT_FALSE(drawn.placements.empty());
  for(const fv::scene::Placement& placement : drawn.placements)
    EXPECT_EQ(placement.prop, id);
}

TEST(SessionSelection, AClickOnAPropSelectsItAndOneOnNothingLetsItGo) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  int         told = 0;
  session.setSelectionListener([&] { ++told; });
  openAndBuild(session, display, ui);
  const uint32_t id = session.document().scene->props.at(0).id;

  session.pickAt({0.25f, 0.5f});
  ASSERT_EQ(display.picks.size(), 1u);
  EXPECT_EQ(display.picks[0].at, glm::vec2(0.25f, 0.5f));
  EXPECT_EQ(session.selected(), 0u);  // not before the display has found it
  display.picks[0].done({.hit = true, .prop = id, .node = 0});
  ASSERT_TRUE(ui.runNext());
  EXPECT_EQ(session.selected(), id);
  ASSERT_TRUE(session.selectedNode());
  EXPECT_EQ(*session.selectedNode(), 0u);
  ASSERT_FALSE(display.outlined.empty());
  EXPECT_EQ(display.outlined.back(), id);
  EXPECT_EQ(told, 1);

  session.pickAt({0.9f, 0.1f});
  display.picks[1].done({});  // the background
  ASSERT_TRUE(ui.runNext());
  EXPECT_EQ(session.selected(), 0u);
  EXPECT_FALSE(session.selectedNode());
  EXPECT_EQ(display.outlined.back(), 0u);
  EXPECT_EQ(told, 2);

  // a hit on what the document no longer has (a prop gone since, or one of none) selects nothing
  session.pickAt({0.5f, 0.5f});
  display.picks[2].done({.hit = true, .prop = id + 100});
  ASSERT_TRUE(ui.runNext());
  EXPECT_EQ(session.selected(), 0u);
  EXPECT_EQ(told, 2);  // nothing changed
}

TEST(SessionSelection, ItIsSetByIdAndGoesWithItsProp) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  openAndBuild(session, display, ui);
  const uint32_t id = session.document().scene->props.at(0).id;

  session.setSelected(id + 1);  // not the document's
  EXPECT_EQ(session.selected(), 0u);
  session.setSelected(id);
  EXPECT_EQ(session.selected(), id);
  EXPECT_FALSE(session.selectedNode());  // not met by a click
  EXPECT_EQ(display.outlined.back(), id);
  session.setSelected(0);
  EXPECT_EQ(session.selected(), 0u);
  EXPECT_EQ(display.outlined.back(), 0u);

  session.setSelected(id);
  openAndBuild(session, display, ui);  // another file in place of the prop
  EXPECT_EQ(session.selected(), 0u);
  EXPECT_EQ(display.outlined.back(), 0u);
}
