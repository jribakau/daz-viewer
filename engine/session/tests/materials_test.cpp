// The session's Material tab: a prop's material edits, each a version of the document and an undo step,
// drawn over its model's own and saved; a DAZ figure's presets put on without reading it again
#include "engine/session/session.hpp"

#include "engine/io/scene_file.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <mutex>

using fv::scene::EditValue;
using fv::session::Display;
using fv::session::Session;
namespace edit = fv::scene::edit;

namespace {

using namespace std::chrono_literals;

// What the loader, the restyler and the display hand back for the UI thread, run when the test says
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
  /// Runs what comes until nothing has for a while, and `session` has nothing on its way (a file, a
  /// draw, a restyle): a busy machine's threads may take longer than the while
  void settle(const Session& session) {
    const auto busy = [&] {
      return session.sceneInfo().loading || std::ranges::any_of(session.document().scene->props, [&](const auto& prop) {
               return session.restyling(prop.id);
             });
    };
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    while(std::chrono::steady_clock::now() < deadline)
      if(!runNext(300ms) && !busy())
        return;
  }

private:
  std::mutex                        m_mutex;
  std::condition_variable           m_posted;
  std::deque<std::function<void()>> m_jobs;
};

// The viewport, as the session sees it: every scene it is asked to build is built at once
struct FakeDisplay : Display {
  std::vector<std::shared_ptr<const fv::scene::RenderScene>> scenes;
  std::vector<std::function<void(Pick)>>                     picks;

  void setStage(const fv::scene::Stage&) override {}
  void setFraming(const fv::scene::Framing&) override {}
  void setScene(std::shared_ptr<const fv::scene::RenderScene> scene, const fv::scene::Bounds&, std::function<void(Built)> done) override {
    scenes.push_back(std::move(scene));
    done({.triangles = 1, .parts = 1});
  }
  void setEnvironmentImage(std::shared_ptr<const fv::scene::EnvironmentImage>, std::function<void(std::string)>) override {}
  void pick(glm::vec2, std::function<void(Pick)> done) override { picks.push_back(std::move(done)); }
};

std::filesystem::path folder() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_session_materials";
  std::filesystem::create_directories(path / "daz" / "data");
  return path;
}

void write(const std::filesystem::path& path, const std::string& text) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

// One triangle, as a glTF file, of the importer's own material
std::filesystem::path writeTriangle() {
  const float positions[] = {0, 0, 0, 1, 0, 0, 0, 2, 0};
  std::ofstream(folder() / "triangle.bin", std::ios::binary).write(reinterpret_cast<const char*>(positions), sizeof(positions));
  write(folder() / "triangle.gltf", R"({"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}], "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
  "buffers": [{"uri": "triangle.bin", "byteLength": 36}], "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 2, 0]}]})");
  return folder() / "triangle.gltf";
}

// A figure in a content library: a body and an eye, each a quad, red; and presets for it
std::filesystem::path writeFigure() {
  const std::filesystem::path daz = folder() / "daz";
  write(daz / "data/figure.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 6, "values": [[0, 0, 0], [100, 0, 0], [200, 0, 0], [0, 0, 100], [100, 0, 100], [200, 0, 100]]},
      "polygon_material_groups": {"count": 2, "values": ["Body", "Eye Left"]},
      "polylist": {"count": 2, "values": [[0, 0, 0, 3, 4, 1], [0, 1, 1, 4, 5, 2]]}}],
    "node_library": [{"id": "Figure", "type": "figure"}]})");
  write(daz / "data/figure.duf", R"({"scene": {
    "nodes": [{"id": "Figure", "url": "/data/figure.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/figure.dsf#body"}]}],
    "materials": [{"id": "Body", "geometry": "#Figure-1", "groups": ["Body", "Eye Left"],
      "diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color", "value": [1, 0, 0]}}}]}})");
  write(daz / "data/blue eyes.duf",
        R"({"scene": {"animations": [{"url": "name://@selection#materials/Eye Left:?diffuse/value", "keys": [[0, [0, 0, 1]]]}]}})");
  write(daz / "data/green skin.duf",
        R"({"scene": {"animations": [{"url": "name://@selection#materials/Body:?diffuse/value", "keys": [[0, [0, 1, 0]]]}]}})");
  write(daz / "data/hat.duf",
        R"({"scene": {"animations": [{"url": "name://@selection#materials/Hat:?diffuse/value", "keys": [[0, [0, 1, 0]]]}]}})");
  return daz;
}

const fv::doc::Prop& onlyProp(const Session& session) {
  return session.document().scene->props.at(0);
}
}  // namespace

TEST(SessionMaterials, AnEditIsDrawnOverTheModelsOwnAndADragIsOneStep) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.open(writeTriangle());
  ui.settle(session);
  const uint32_t id          = onlyProp(session).id;
  const float    ownRough    = onlyProp(session).model->materials[0].roughness;
  const auto     modelBefore = onlyProp(session).model;

  // a slider dragged: three values, one step
  for(const float roughness : {0.3f, 0.4f, 0.5f})
    EXPECT_TRUE(session.setMaterialValues(id, {0}, {{std::string(edit::kRoughness), EditValue(roughness)}}, "Roughness").empty());
  ui.settle(session);
  EXPECT_FLOAT_EQ(fv::doc::materialsOf(onlyProp(session))[0].roughness, 0.5f);
  EXPECT_EQ(onlyProp(session).model, modelBefore);  // its geometry shared, its own material as it was
  EXPECT_FLOAT_EQ(modelBefore->materials[0].roughness, ownRough);
  ASSERT_FALSE(display.scenes.empty());
  EXPECT_FLOAT_EQ(display.scenes.back()->materials[0].roughness, 0.5f);  // drawn
  EXPECT_EQ(session.history().undoLabel(), "Roughness");
  session.undo();
  EXPECT_FLOAT_EQ(fv::doc::materialsOf(onlyProp(session))[0].roughness, ownRough);
  EXPECT_FALSE(session.history().canUndo());
  session.redo();
  EXPECT_FLOAT_EQ(fv::doc::materialsOf(onlyProp(session))[0].roughness, 0.5f);

  // another value is another step; a reset takes them all off
  EXPECT_TRUE(
      session.setMaterialValues(id, {0}, {{std::string(edit::kColor), EditValue(glm::vec3(0, 1, 0))}}, "Base color").empty());
  EXPECT_EQ(glm::vec3(fv::doc::materialsOf(onlyProp(session))[0].baseColor), glm::vec3(0, 1, 0));
  session.resetMaterials(id);
  EXPECT_FALSE(onlyProp(session).materials);
  session.undo();
  EXPECT_EQ(fv::doc::editsOf(onlyProp(session), 0).values().size(), 2u);

  // a DAZ surface's value, refused on a glTF's: nothing changes
  const auto before = session.document().scene;
  EXPECT_FALSE(session
                   .setMaterialValues(id, {0}, {{std::string(edit::kBaseMap), EditValue(std::string("/Runtime/x.png"))}}, "Map")
                   .empty());
  EXPECT_FALSE(session.setMaterialValues(id, {0}, {{"sparkle", EditValue(1.0f)}}, "Sparkle").empty());
  EXPECT_EQ(session.document().scene, before);
}

TEST(SessionMaterials, AClickPicksThePartItMet) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.open(writeTriangle());
  ui.settle(session);
  const uint32_t id = onlyProp(session).id;
  session.pickAt({0.5f, 0.5f});
  ASSERT_EQ(display.picks.size(), 1u);
  display.picks[0]({.hit = true, .prop = id, .node = 0, .part = 0});
  ui.settle(session);
  EXPECT_EQ(session.selected(), id);
  EXPECT_EQ(session.selectedPart(), 0u);
  EXPECT_EQ(session.pickCount(), 1u);
  // the same part met again is a pick all the same: the Material tab picks its surface again
  session.pickAt({0.5f, 0.5f});
  display.picks[1]({.hit = true, .prop = id, .node = 0, .part = 0});
  ui.settle(session);
  EXPECT_EQ(session.pickCount(), 2u);
  session.setSelected(0);
  EXPECT_FALSE(session.selectedPart());
}

TEST(SessionMaterials, EditsAreSavedAndReadBack) {
  const std::filesystem::path path = folder() / "edited.fvscene";
  {
    FakeDisplay display;
    UiQueue     ui;
    Session     session(display, ui.poster());
    session.open(writeTriangle());
    ui.settle(session);
    const uint32_t id = onlyProp(session).id;
    ASSERT_TRUE(
        session.setMaterialValues(id, {0}, {{std::string(edit::kMetal), EditValue(std::string("gold"))}}, "Gold").empty());
    ASSERT_TRUE(session.save(path).empty());
    const auto file = fv::io::readSceneFile(path);
    ASSERT_TRUE(file.ok()) << file.error;
    ASSERT_EQ(file.props.size(), 1u);
    ASSERT_EQ(file.props[0].materials.size(), 1u);
    EXPECT_EQ(file.props[0].materials[0].second.text(edit::kMetal), "gold");
  }
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.open(path);
  ui.settle(session);
  ASSERT_EQ(session.document().scene->props.size(), 1u);
  EXPECT_EQ(fv::doc::editsOf(onlyProp(session), 0).text(edit::kMetal), "gold");
  EXPECT_EQ(glm::vec3(fv::doc::materialsOf(onlyProp(session))[0].baseColor), fv::scene::findMetal("gold")->f0);
}

TEST(SessionMaterials, AFiguresPresetGoesOnWithoutReadingHerAgain) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({writeFigure()});
  session.addDazAsset("data/figure.duf", "character");
  ui.settle(session);
  ASSERT_EQ(session.document().scene->props.size(), 1u);
  const fv::doc::Prop& added = onlyProp(session);
  const uint32_t       id    = added.id;
  const auto           model = added.model;
  ASSERT_TRUE(model);
  ASSERT_EQ(model->materials.size(), 2u);
  ASSERT_EQ(model->surfaces.size(), 2u);
  EXPECT_EQ(model->surfaces[1].kind, fv::scene::SurfaceKind::Eye);

  // an eye's colour edited, then eyes chosen: the eyes swap, their colour edited taken off
  ASSERT_TRUE(session.setMaterialValues(id, {1}, {{std::string(edit::kRoughness), EditValue(0.1f)}}, "Roughness").empty());
  ASSERT_TRUE(session.setMaterialValues(id, {0}, {{std::string(edit::kRoughness), EditValue(0.2f)}}, "Body").empty());
  session.applyMaterialPreset(id, "data/blue eyes.duf");
  EXPECT_TRUE(session.restyling(id));
  ui.settle(session);
  EXPECT_FALSE(session.restyling(id));
  const fv::doc::Prop& eyed = onlyProp(session);
  EXPECT_EQ(eyed.model, model);                                // not read again
  EXPECT_EQ(session.history().undoLabel(), "Eyes blue eyes");  // it lands on her eyes alone: they swap
  ASSERT_TRUE(eyed.materials && eyed.materials->made);
  EXPECT_EQ(eyed.materials->choices.eyes, "data/blue eyes.duf");
  EXPECT_EQ(glm::vec3(fv::doc::materialsOf(eyed)[1].baseColor), glm::vec3(0, 0, 1));
  EXPECT_TRUE(fv::doc::editsOf(eyed, 1).empty());
  EXPECT_FLOAT_EQ(fv::doc::materialsOf(eyed)[0].roughness, 0.2f);  // the body's edit stays
  EXPECT_EQ(glm::vec3(display.scenes.back()->materials[1].baseColor), glm::vec3(0, 0, 1));

  // a skin preset, of the whole of her skin: one of her presets
  session.applyMaterialPreset(id, "data/green skin.duf");
  ui.settle(session);
  EXPECT_EQ(onlyProp(session).materials->choices.presets, std::vector<std::string>{"data/green skin.duf"});
  EXPECT_EQ(glm::vec3(fv::doc::materialsOf(onlyProp(session))[0].baseColor), glm::vec3(0, 1, 0));

  // undone: her eyes as they were, and her edit back
  session.undo();
  session.undo();
  EXPECT_EQ(glm::vec3(fv::doc::materialsOf(onlyProp(session))[1].baseColor), glm::vec3(1, 0, 0));
  EXPECT_EQ(fv::doc::editsOf(onlyProp(session), 1).number(edit::kRoughness), 0.1f);
  EXPECT_TRUE(session.takeErrors().empty());

  // one for none of her surfaces changes nothing, and says why
  const auto before = session.document().scene;
  session.applyMaterialPreset(id, "data/hat.duf");
  ui.settle(session);
  EXPECT_EQ(session.document().scene, before);
  EXPECT_EQ(session.takeErrors().size(), 1u);
}
