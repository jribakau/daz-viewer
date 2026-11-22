// The weather as the session keeps it: the haze and the rain lighting steps, a figure's rain on its skin an
// undo step its scene file keeps, and what the draws put with their scenes (session/session_rain.*)
#include "engine/daz/editable.hpp"
#include "engine/scene/flat_prop.hpp"
#include "engine/session/session.hpp"
#include "engine/session/session_rain.hpp"
#include "engine/session/session_wardrobe.hpp"

#include <gtest/gtest.h>
#include <json.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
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
  // saved again, the record's rain goes with it: it opens dry, as the document is
  in.close();  // (Windows won't replace a file open)
  ASSERT_EQ(session.save(saved), "");
  std::ifstream again(saved, std::ios::binary);
  const Json    dried = Json::parse(again);
  EXPECT_FALSE(dried.at("props")[0].at("figure").contains("rain"));
  EXPECT_TRUE(dried.at("props")[0].at("figure").contains("worn"));  // the rest of its record as it was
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

namespace {
glm::mat4 moved(const glm::vec3& by) {
  glm::mat4 m(1.0f);
  m[3] = glm::vec4(by, 1.0f);
  return m;
}

// A figure's model at its cage, at a node lifted 2 m: its skin (two triangles, the skin's and the nails',
// their shared edge from (1,0,0) to (0,1,0) split at the UV seam between them), a garment, a shell of skin
// it hides, and a shell of skin whose set was never made (no vertices, its part as it was)
fv::scene::Model rainedOn() {
  fv::scene::Model model;
  model.materials = {{.name = "skin"}, {.name = "nails"}, {.name = "cloth"}, {.name = "shell"}};
  model.nodes     = {{.name = "root", .parent = std::nullopt, .local = moved({0, 2, 0})}};
  fv::scene::ModelVertices skin;
  skin.vertices.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}, {1, 0, 0}, {0, 1, 0}};
  skin.vertices.texCoords = {{0, 0}, {1, 0}, {0, 1}, {0.6f, 0.6f}, {0.5f, 0}, {0, 0.5f}};
  fv::scene::ModelVertices cloth;
  cloth.vertices.positions       = {{0, 0, 1}, {1, 0, 1}, {0, 1, 1}};
  cloth.vertices.texCoords       = {{0, 0}, {1, 0}, {0, 1}};
  fv::scene::ModelVertices shell = cloth;
  model.vertices                 = {skin, cloth, shell, fv::scene::ModelVertices{}};
  model.parts                    = {{.vertices = 0, .indices = {0, 1, 2}, .material = 0},
                                    {.vertices = 0, .indices = {4, 3, 5}, .material = 1},
                                    {.vertices = 1, .indices = {0, 1, 2}, .material = 2},
                                    {.vertices = 2, .indices = {0, 1, 2}, .material = 3},
                                    {.vertices = 3, .indices = {0, 1, 2}, .material = 3}};
  for(uint32_t p = 0; p < 5; ++p)
    model.placements.push_back({.part = p, .node = 0});
  return model;
}
}  // namespace

TEST(SessionWeather, TheRainRunsOnTheSkinOverItsSeamsAndWhatItShows) {
  using fv::scene::WaterTables;
  const fv::scene::Model              model    = rainedOn();
  const uint32_t                      flags[]  = {WaterTables::kTakes | WaterTables::kKeepsDry, WaterTables::kTakes, 0u,
                                                  WaterTables::kTakes | WaterTables::kKeepsDry};
  const uint32_t                      hidden[] = {2};
  const fv::session::detail::RainSkin skin     = fv::session::detail::rainSkinOf(model, {}, hidden, flags);
  // the skin's set alone, both its parts: the seam's two sides one vertex, so a run goes on from the skin onto
  // the nails (the old renderer's surface of its cage); the garment, the shell hidden and the shell never made
  // left out
  EXPECT_EQ(skin.vertex.size(), 4u);
  ASSERT_EQ(skin.surface.triangles(), 2u);
  EXPECT_EQ(skin.surface.group[0], 0);
  EXPECT_EQ(skin.surface.group[1], 1);
  EXPECT_EQ(skin.surface.across[1], 5);  // the edge from 1 to 2 across into the nails' from 2 to 1
  EXPECT_EQ(skin.surface.across[5], 1);
  EXPECT_FLOAT_EQ(skin.surface.uv[6], 0.5f);  // each corner its own side's texture coordinates
  // where the model stands them, at its own pose; and where the pass's pose stands them
  const std::vector<glm::vec3> rest = fv::session::detail::rainPositions(skin, model, {});
  ASSERT_EQ(rest.size(), 4u);
  EXPECT_EQ(rest[1], glm::vec3(1, 2, 0));
  const std::vector<glm::vec3> posed = fv::session::detail::rainPositions(skin, model, {moved({0, 0, 3})});
  EXPECT_EQ(posed[1], glm::vec3(1, 0, 3));
  // shown, the shell is rained on too; the set never made is still left out, its part pointing past it
  const fv::session::detail::RainSkin shown = fv::session::detail::rainSkinOf(model, {}, {}, flags);
  EXPECT_EQ(shown.vertex.size(), 7u);
  EXPECT_EQ(shown.surface.triangles(), 3u);
}

TEST(SessionWeather, ASubDFiguresRainRunsOnItsCage) {
  // a quad's cage: its corners' texture coordinates, the second's a seam's own; drawn refined (its part's
  // indices are of what it refines to, never read)
  fv::scene::Model model;
  model.materials = {{.name = "skin"}};
  model.nodes     = {{.name = "root"}};
  fv::scene::ModelVertices cage;
  cage.vertices.positions                     = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
  auto subdivision                            = std::make_shared<fv::scene::Subdivision>();
  subdivision->cageCount                      = 4;
  cage.subdivision                            = subdivision;
  model.vertices                              = {cage};
  model.parts                                 = {{.vertices = 0, .indices = {0, 1, 2, 5, 6, 7}, .material = 0}};
  model.placements                            = {{.part = 0, .node = 0}};
  auto mesh                                   = std::make_shared<fv::daz::PolygonMesh>();
  mesh->positions                             = {{0, 0, 0}, {100, 0, 0}, {100, 100, 0}, {0, 100, 0}};
  mesh->polygonStart                          = {0, 4};
  mesh->corners                               = {0, 1, 2, 3};
  mesh->materialOf                            = {0};
  auto uvs                                    = std::make_shared<fv::daz::UvSet>();
  uvs->uvs                                    = {{0, 0}, {1, 0}, {1, 1}, {0, 1}, {0.9f, 0.1f}};
  uvs->atCorner[1]                            = 4;  // polygon 0's corner at position 1
  const fv::session::detail::RainCage cages[] = {{.set = 0, .mesh = mesh, .uvs = uvs, .groups = 1}};
  const uint32_t                      flags[] = {fv::scene::WaterTables::kTakes};
  const fv::session::detail::RainSkin skin    = fv::session::detail::rainSkinOf(model, cages, {}, flags);
  // fanned from its first corner, as the old renderer's rainSurface of a refined mesh
  ASSERT_EQ(skin.surface.triangles(), 2u);
  EXPECT_EQ(skin.surface.tris, (std::vector<uint32_t>{0, 1, 2, 0, 2, 3}));
  EXPECT_EQ(skin.surface.across[2], 3);  // the diagonal, shared
  EXPECT_FLOAT_EQ(skin.surface.uv[2], 0.9f);
  EXPECT_EQ(skin.vertex.size(), 4u);
  // without its cage, or with one that isn't the set's, it is left out
  EXPECT_EQ(fv::session::detail::rainSkinOf(model, {}, {}, flags).surface.triangles(), 0u);
  auto other = std::make_shared<fv::daz::PolygonMesh>(*mesh);
  other->positions.push_back({0, 0, 0});
  const fv::session::detail::RainCage wrong[] = {{.set = 0, .mesh = other, .uvs = uvs, .groups = 1}};
  EXPECT_EQ(fv::session::detail::rainSkinOf(model, wrong, {}, flags).surface.triangles(), 0u);
}

TEST(SessionWeather, TheRainsSkinIsPosedAsItsFlattenPosesIt) {
  // a figure of an arm skinned to a joint under the root, and a hat at the root
  fv::scene::Model model;
  model.materials = {{.name = "arm"}, {.name = "hat"}};
  model.nodes     = {{.name = "root", .parent = std::nullopt, .local = moved({0, 1, 0})},
                     {.name = "arm", .parent = 0u, .local = glm::mat4(1.0f)}};
  model.skins     = {{.joints = {1}, .inverseBinds = {moved({0, -1, 0})}}};
  fv::scene::ModelVertices arm;
  arm.vertices.positions = {{0, 1, 0}, {1, 1, 0}, {0, 2, 0}};
  arm.vertices.texCoords = {{0, 0}, {1, 0}, {0, 1}};
  arm.skin               = 0u;
  arm.influences         = {{.joints  = std::vector<glm::u16vec4>(3, glm::u16vec4(0)),
                             .weights = std::vector<glm::vec4>(3, glm::vec4(1, 0, 0, 0))}};
  fv::scene::ModelVertices hat;
  hat.vertices.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
  hat.vertices.texCoords = {{0, 0}, {1, 0}, {0, 1}};
  model.vertices         = {arm, hat};
  model.parts = {{.vertices = 0, .indices = {0, 1, 2}, .material = 0}, {.vertices = 1, .indices = {0, 1, 2}, .material = 1}};
  model.placements = {{.part = 0, .node = 1}, {.part = 1, .node = 0}};
  ASSERT_EQ(model.firstProblem(), "");
  // the arm turned a quarter about z and moved
  fv::scene::NodePose pose                    = {moved({0, 1, 0}), moved({0.5f, 0, 0})};
  pose[1][0]                                  = glm::vec4(0, 1, 0, 0);
  pose[1][1]                                  = glm::vec4(-1, 0, 0, 0);
  const uint32_t                      flags[] = {fv::scene::WaterTables::kTakes, fv::scene::WaterTables::kTakes};
  const fv::session::detail::RainSkin skin    = fv::session::detail::rainSkinOf(model, {}, {}, flags);
  ASSERT_EQ(skin.vertex.size(), 6u);
  const std::vector<glm::vec3> positions = fv::session::detail::rainPositions(skin, model, pose);
  // where the flatten in the model's own space draws them: the arm by its skin, the hat at its node
  const auto flat = fv::scene::flattenProp(model, pose, glm::mat4(1.0f), {.skinInPlace = true}, nullptr);
  for(size_t k = 0; k < skin.vertex.size(); ++k) {
    const uint32_t set = skin.set[k];
    glm::vec3      at  = flat->scene.vertices[set].positions[skin.vertex[k]];
    for(const fv::scene::Placement& placement : flat->scene.placements)
      if(flat->scene.parts[placement.part].vertices == set) {
        at = glm::vec3(placement.toWorld * glm::vec4(at, 1.0f));
        break;
      }
    EXPECT_NEAR(glm::distance(positions[k], at), 0.0f, 1e-5f) << "vertex " << k;
  }
}

// With FV_DAZ_LIBRARY naming a content folder: Leyla 9 opened from a file that rains on her skin has her pass
// run on what the open made, with no edit after it (it never waited on a flatten of her); on her SubD body's
// cage, a sixteenth of what her second level draws, its seams welded so her water runs on over them
TEST(SessionWeather, RealLibrarysLeylaOpenedRainingIsRainedOnWithoutAnEdit) {
  char*  variable = nullptr;
  size_t length   = 0;
  if(_dupenv_s(&variable, &length, "FV_DAZ_LIBRARY") != 0 || !variable)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  const std::filesystem::path root(std::u8string(reinterpret_cast<const char8_t*>(variable)));
  std::free(variable);
  const std::filesystem::path sample = std::filesystem::path(__FILE__).parent_path() / "../../../samples/Leyla 9.fvscene";
  if(!std::filesystem::exists(root / "People/Genesis 9/Characters/Leyla 9.duf") || !std::filesystem::exists(sample))
    GTEST_SKIP() << "Leyla 9 isn't in the content library";
  std::ifstream in(sample, std::ios::binary);
  Json          file = Json::parse(in);
  for(Json& prop : file.at("props"))
    if(prop.value("kind", "") == "figure")
      prop["figure"]["rain"] = Json::parse(R"({"on": true, "amount": 0.5, "time": 5, "dried": 0, "seed": 3})");
  const std::filesystem::path raining = folder() / "raining.fvscene";
  std::ofstream(raining, std::ios::binary) << file.dump(2);

  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({root});
  session.setViewSize(800, 600);
  session.open(raining);
  const auto rained = [&]() -> const fv::doc::Prop* {
    for(const fv::doc::Prop& prop : session.document().scene->props)
      if(prop.figure && prop.model && prop.rain && prop.rain->on)
        return &prop;
    return nullptr;
  };
  // the draws built as they are asked for, and what the session posts run, until her pass lands
  Session::SkinRainStats stats;
  for(int jobs = 0; jobs < 4000; ++jobs) {
    for(std::function<void(Display::Built)>& done : display.built)
      if(done)
        std::exchange(done, nullptr)({});
    const bool busy = session.sceneInfo().loading || std::ranges::any_of(session.document().scene->props, [&](const auto& p) {
                        return session.restyling(p.id) || session.dressing(p.id);
                      });
    if(const fv::doc::Prop* prop = rained(); prop && !busy) {
      stats = session.skinRainStats(prop->id);
      if(stats.passes > 0 && !stats.busy)
        break;
    }
    ASSERT_TRUE(ui.runNext(120s)) << "her pass never landed";
  }
  const fv::doc::Prop* prop = rained();
  ASSERT_TRUE(prop);
  EXPECT_GE(stats.passes, 1);  // of what the open made, the last of it
  EXPECT_GT(stats.landed, 0);
  EXPECT_GT(stats.beads + stats.tracks, 0);

  // what it ran on: her cage, closed but for its few holes (the eyes', the mouth's)
  std::vector<uint32_t> flags;
  for(const fv::scene::SurfaceFacts& facts : prop->model->surfaces)
    flags.push_back(fv::session::detail::waterFlagsOf(facts));
  const std::vector<fv::session::detail::RainCage> cages = fv::session::detail::rainCagesOf(*prop->figure, *prop->model);
  const fv::session::detail::RainSkin skin =
      fv::session::detail::rainSkinOf(*prop->model, cages, fv::session::hiddenSets(*prop), flags);
  ASSERT_GT(skin.surface.triangles(), 0u);
  size_t drawn = 0;  // the triangles its second level draws of the sets rained on
  for(const fv::scene::Part& part : prop->model->parts)
    if(std::ranges::find(skin.set, part.vertices) != skin.set.end())
      drawn += part.triangleCount();
  EXPECT_LT(skin.surface.triangles() * 8, drawn);
  const auto open = std::ranges::count(skin.surface.across, -1);
  EXPECT_LT(double(open), 0.02 * double(skin.surface.across.size())) << open << " of " << skin.surface.across.size();
  session.stop();
}
