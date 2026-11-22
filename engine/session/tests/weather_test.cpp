// The weather as the session keeps it: the haze and the rain lighting steps, a figure's rain on its skin an
// undo step its scene file keeps, and what the draws put with their scenes (session/session_rain.*)
#include "engine/session/session.hpp"
#include "engine/session/session_rain.hpp"

#include <gtest/gtest.h>
#include <json.hpp>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>

using fv::scene::Surroundings;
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

std::filesystem::path folder() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_session_weather"
                                     / testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::create_directories(path);
  return path;
}

// A scene file of a DAZ character no content library has: the document keeps it, unread
std::filesystem::path writeFigure() {
  std::ofstream(folder() / "figure.fvscene", std::ios::binary)
      << R"({"version": 3, "app": "Figure Viewer", "props": [{"id": "p:1", "kind": "character", "name": "Leyla", "parent": null,
     "visible": true, "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "s": [1, 1, 1]},
     "source": {"path": null, "rel": "People/Genesis 9/Leyla.duf", "format": "duf"},
     "figure": {"worn": [], "morphs": {}, "pose": [], "materials": {}, "materialPresets": [], "dforce": false}}],
  "lighting": {"envSource": "studio", "hazeEnabled": false, "rainEnabled": false}})";
  return folder() / "figure.fvscene";
}

// Runs what the session posted until `done`
template <class Done>
void runUntil(UiQueue& ui, Done done) {
  for(int i = 0; i < 200 && !done(); ++i)
    if(!ui.runNext(2s))
      break;
}
}  // namespace

TEST(SessionWeather, TheHazeAndTheRainAreLightingSteps) {
  UiQueue      ui;
  FakeDisplay  display;
  Session      session(display, ui.poster());
  Surroundings weather = session.document().stage.surroundings;
  weather.haze.on      = true;
  weather.rain.on      = true;
  session.setSurroundings(weather);
  EXPECT_TRUE(session.document().stage.surroundings.haze.on);
  EXPECT_TRUE(display.stages.back().surroundings.rain.on);  // drawn with it
  session.undo();
  EXPECT_FALSE(session.document().stage.surroundings.haze.on);
  EXPECT_FALSE(session.document().stage.surroundings.rain.on);
  session.redo();
  EXPECT_TRUE(session.document().stage.surroundings.haze.on);
  session.stop();
}

TEST(SessionWeather, AFiguresRainIsAnUndoStepItsFileKeeps) {
  UiQueue     ui;
  FakeDisplay display;
  Session     session(display, ui.poster());
  session.open(writeFigure());
  runUntil(ui, [&] { return !session.document().scene->props.empty(); });
  ASSERT_EQ(session.document().scene->props.size(), 1u);
  const uint32_t id = session.document().scene->props[0].id;
  EXPECT_FALSE(session.document().scene->props[0].rain);
  session.setSkinRain(id, {.on = true, .amount = 0.4f, .timeS = 45.0f, .seed = 3});
  ASSERT_TRUE(session.document().scene->props[0].rain);
  EXPECT_FLOAT_EQ(session.document().scene->props[0].rain->amount, 0.4f);
  EXPECT_TRUE(session.history().canUndo());
  // the same again is no step; a value past its range is held to it
  session.setSkinRain(id, {.on = true, .amount = 0.4f, .timeS = 45.0f, .seed = 3});
  session.setSkinRain(id, {.on = true, .amount = 0.4f, .timeS = 900.0f, .seed = 3});
  EXPECT_EQ(session.document().scene->props[0].rain->timeS, fv::scene::SkinRain::kMostTimeS);

  const std::filesystem::path saved = folder() / "saved.fvscene";
  ASSERT_EQ(session.save(saved), "");
  std::ifstream in(saved, std::ios::binary);
  const Json    file = Json::parse(in);
  EXPECT_EQ(file.at("props")[0].at("figure").at("rain"),
            Json::parse(R"({"on": true, "amount": 0.4, "time": 120, "dried": 0, "seed": 3})"));
  session.undo();
  session.undo();
  EXPECT_FALSE(session.document().scene->props[0].rain);  // as the file had it: none
  session.stop();
}

TEST(SessionWeather, ADrawPutsEachFiguresWaterInItsMaterials) {
  using fv::scene::WaterTables;
  const auto layers = std::make_shared<fv::session::detail::SkinLayers>();
  (*layers)[1].damp = 0.8f;
  (*layers)[1].items.push_back(
      {.a = {0.5f, 0.5f}, .b = {0.5f, 0.5f}, .toTangent = {0.1f, 0.0f, 0.0f, 0.1f}, .radius = 1e-3f, .height = 4e-4f});
  (*layers)[0].damp = 0.8f;  // not skin: not drawn
  // two props: a figure of two materials (eyes, skin) from the scene's third, and a glTF of none
  const std::map<uint32_t, uint32_t> bases = {{7, 2}, {9, 0}};
  const std::map<uint32_t, std::vector<uint32_t>> flags = {{7, {WaterTables::kKeepsDry, WaterTables::kTakes | WaterTables::kKeepsDry}}};
  const auto tables = fv::session::detail::sceneWater(4, bases, flags, {{7, layers}});
  ASSERT_TRUE(tables);
  ASSERT_EQ(tables->grids.size(), 4u);
  EXPECT_EQ(tables->grids[2].flags, WaterTables::kKeepsDry);
  EXPECT_EQ(tables->grids[2].damp, 0.0f);  // the eyes take no water
  EXPECT_EQ(tables->grids[3].flags, WaterTables::kTakes | WaterTables::kKeepsDry);
  EXPECT_FLOAT_EQ(tables->grids[3].damp, 0.8f);
  EXPECT_GT(tables->grids[3].width, 0u);
  EXPECT_EQ(tables->grids[0].flags, 0u);
  // a scene of no DAZ surfaces: none
  EXPECT_FALSE(fv::session::detail::sceneWater(4, bases, {}, {}));
  // what takes the rain's water, and what doesn't soak it up
  EXPECT_EQ(fv::session::detail::waterFlagsOf({.kind = fv::scene::SurfaceKind::Nails}), WaterTables::kTakes);
  EXPECT_EQ(fv::session::detail::waterFlagsOf({.kind = fv::scene::SurfaceKind::Hair}), 0u);
}

TEST(SessionWeather, TheRainRunsOnTheSetsThatHoldTheSkin) {
  // a flatten of two sets: one with a skin part and an eye part, the other a garment
  fv::scene::RenderScene flat;
  fv::scene::Vertices    skin{.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}},
                              .texCoords = {{0, 0}, {1, 0}, {0, 1}, {1, 1}}};
  fv::scene::Vertices    cloth{.positions = {{0, 0, 1}, {1, 0, 1}, {0, 1, 1}}, .texCoords = {{0, 0}, {1, 0}, {0, 1}}};
  flat.vertices.push_back(std::move(skin));
  flat.vertices.push_back(std::move(cloth));
  flat.parts.push_back({.vertices = 0, .indices = fv::scene::SharedVector<uint32_t>({0, 1, 2}), .material = 0});
  flat.parts.push_back({.vertices = 0, .indices = fv::scene::SharedVector<uint32_t>({1, 3, 2}), .material = 1});
  flat.parts.push_back({.vertices = 1, .indices = fv::scene::SharedVector<uint32_t>({0, 1, 2}), .material = 2});
  glm::mat4 lifted(1.0f);
  lifted[3] = glm::vec4(0.0f, 2.0f, 0.0f, 1.0f);
  for(uint32_t p = 0; p < 3; ++p)
    flat.placements.push_back({.part = p, .toWorld = lifted});
  const uint32_t                      flags[] = {fv::scene::WaterTables::kTakes, 0u, 0u};
  const fv::session::detail::RainBody body    = fv::session::detail::rainBodyOf(flat, {}, flags);
  EXPECT_EQ(body.positions.size(), 4u);  // the body's set alone, both its parts
  EXPECT_EQ(body.surface.triangles(), 2u);
  EXPECT_EQ(body.surface.group[1], 1);
  EXPECT_FLOAT_EQ(body.positions[0].y, 2.0f);  // where its placement stands it
  EXPECT_EQ(body.surface.across[1], 5);        // the two triangles share the edge from 1 to 2
}
