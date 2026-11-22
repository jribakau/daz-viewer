// The session's Material tab: a prop's material edits, each a version of the document and an undo step,
// drawn over its model's own and saved; a DAZ figure's presets put on without reading it again
#include "engine/session/session.hpp"

#include "engine/daz/editable.hpp"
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

// A figure of four surfaces, her body, lips, arms and an eye, and presets for her skin and her lips
std::filesystem::path writeSkinnedFigure() {
  const std::filesystem::path daz = writeFigure();
  write(daz / "data/four.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 10, "values": [[0, 0, 0], [100, 0, 0], [200, 0, 0], [300, 0, 0], [400, 0, 0],
        [0, 0, 100], [100, 0, 100], [200, 0, 100], [300, 0, 100], [400, 0, 100]]},
      "polygon_material_groups": {"count": 4, "values": ["Body", "Lips", "Arms", "Eye Left"]},
      "polylist": {"count": 4, "values": [[0, 0, 0, 5, 6, 1], [0, 1, 1, 6, 7, 2], [0, 2, 2, 7, 8, 3], [0, 3, 3, 8, 9, 4]]}}],
    "node_library": [{"id": "Figure", "type": "figure"}]})");
  write(daz / "data/four.duf", R"({"scene": {
    "nodes": [{"id": "Figure", "url": "/data/four.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/four.dsf#body"}]}],
    "materials": [{"id": "Body", "geometry": "#Figure-1", "groups": ["Body", "Lips", "Arms", "Eye Left"],
      "diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color", "value": [1, 0, 0]}}}]}})");
  write(daz / "data/tan skin.duf", R"({"scene": {"animations": [
    {"url": "name://@selection#materials/Body:?diffuse/value", "keys": [[0, [0.8, 0.6, 0.4]]]},
    {"url": "name://@selection#materials/Lips:?diffuse/value", "keys": [[0, [0.8, 0.6, 0.4]]]},
    {"url": "name://@selection#materials/Arms:?diffuse/value", "keys": [[0, [0.8, 0.6, 0.4]]]}]}})");
  write(daz / "data/gloss.duf",
        R"({"scene": {"animations": [{"url": "name://@selection#materials/Lips:?diffuse/value", "keys": [[0, [1, 1, 1]]]}]}})");
  return daz;
}

// writeFigure's figure, a body and an eye, with a dial that lifts a corner of her body 10 cm, and her
// presets: in a library of the test's own
std::filesystem::path writeShapedFigure() {
  const std::filesystem::path daz = folder() / "daz shaped" / testing::UnitTest::GetInstance()->current_test_info()->name();
  write(daz / "data/figure.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 6, "values": [[0, 0, 0], [100, 0, 0], [200, 0, 0], [0, 0, 100], [100, 0, 100], [200, 0, 100]]},
      "polygon_material_groups": {"count": 2, "values": ["Body", "Eye Left"]},
      "polylist": {"count": 2, "values": [[0, 0, 0, 3, 4, 1], [0, 1, 1, 4, 5, 2]]}}],
    "node_library": [{"id": "Figure", "type": "figure"}]})");
  write(daz / "data/figure.duf", R"({"scene": {
    "nodes": [{"id": "Figure", "url": "/data/figure.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/figure.dsf#body"}]}],
    "materials": [{"id": "Body", "geometry": "#Figure-1", "groups": ["Body", "Eye Left"],
      "diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color", "value": [1, 0, 0]}}}]}})");
  write(daz / "data/Morphs/Test/Lift.dsf", R"({"modifier_library": [{"id": "Lift", "name": "Lift", "parent": "#Figure",
      "channel": {"id": "value", "label": "Lift", "value": 0}, "morph": {"vertex_count": 6, "deltas": {"values": [[0, 0, 10, 0]]}}}]})");
  write(daz / "data/blue eyes.duf",
        R"({"scene": {"animations": [{"url": "name://@selection#materials/Eye Left:?diffuse/value", "keys": [[0, [0, 0, 1]]]}]}})");
  write(daz / "data/green skin.duf",
        R"({"scene": {"animations": [{"url": "name://@selection#materials/Body:?diffuse/value", "keys": [[0, [0, 1, 0]]]}]}})");
  return daz;
}

const fv::doc::Prop& onlyProp(const Session& session) {
  return session.document().scene->props.at(0);
}
}  // namespace

TEST(SessionMaterials, AFiguresRestyleAndItsReshapeEachKeepTheOther) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({writeShapedFigure()});
  session.addDazAsset("data/figure.duf", "character");
  ui.settle(session);
  ASSERT_EQ(session.document().scene->props.size(), 1u);
  const uint32_t id   = onlyProp(session).id;
  const auto     rest = onlyProp(session).model;
  ASSERT_TRUE(onlyProp(session).figure);
  const auto drawnEye = [&] { return glm::vec3(display.scenes.back()->materials[1].baseColor); };

  // reshaped, then restyled: what her materials are made from is her figure's, whatever model of it
  session.setDials(id, {{"Lift", 1.0f}}, "Set Lift");
  ui.settle(session);
  const auto lifted = onlyProp(session).model;
  ASSERT_NE(lifted, rest);
  session.applyMaterialPreset(id, "data/blue eyes.duf");
  ui.settle(session);
  EXPECT_TRUE(session.takeErrors().empty());
  EXPECT_EQ(session.history().undoLabel(), "Eyes blue eyes");
  EXPECT_EQ(onlyProp(session).model, lifted);  // the restyle kept the reshape
  EXPECT_EQ(glm::vec3(fv::doc::materialsOf(onlyProp(session))[1].baseColor), glm::vec3(0, 0, 1));
  EXPECT_NEAR(display.scenes.back()->bounds().max.y, 0.1f, 1e-5f);
  EXPECT_EQ(drawnEye(), glm::vec3(0, 0, 1));

  // reshaped again, its restyle asked for, and the reshape undone before the restyle lands: made for
  // one model of her, it lands on the other
  session.setDials(id, {{"Lift", 0.5f}}, "Set Lift");
  ui.settle(session);
  ASSERT_NE(onlyProp(session).model, lifted);
  session.applyMaterialPreset(id, "data/green skin.duf");
  session.undo();
  ASSERT_EQ(onlyProp(session).model, lifted);
  ui.settle(session);
  EXPECT_TRUE(session.takeErrors().empty());
  EXPECT_EQ(session.history().undoLabel(), "Skin green skin");
  EXPECT_EQ(onlyProp(session).model, lifted);
  EXPECT_EQ(onlyProp(session).shaping->dials, (fv::doc::DialValues{{"Lift", 1.0f}}));
  EXPECT_EQ(glm::vec3(fv::doc::materialsOf(onlyProp(session))[0].baseColor), glm::vec3(0, 1, 0));
  EXPECT_EQ(glm::vec3(fv::doc::materialsOf(onlyProp(session))[1].baseColor), glm::vec3(0, 0, 1));

  // restyled, then reshaped: the reshape keeps her materials
  session.setDials(id, {{"Lift", 0.25f}}, "Set Lift");
  ui.settle(session);
  EXPECT_NE(onlyProp(session).model, lifted);
  EXPECT_EQ(glm::vec3(fv::doc::materialsOf(onlyProp(session))[0].baseColor), glm::vec3(0, 1, 0));
  EXPECT_NEAR(display.scenes.back()->bounds().max.y, 0.025f, 1e-5f);
  EXPECT_EQ(glm::vec3(display.scenes.back()->materials[0].baseColor), glm::vec3(0, 1, 0));
  EXPECT_EQ(drawnEye(), glm::vec3(0, 0, 1));
}

TEST(SessionMaterials, ARestyleThatLandsDuringADragLeavesTheDragOneStep) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({writeShapedFigure()});
  session.addDazAsset("data/figure.duf", "character");
  ui.settle(session);
  ASSERT_EQ(session.document().scene->props.size(), 1u);
  const uint32_t    id    = onlyProp(session).id;
  const std::string added = session.history().undoLabel();
  const auto        eye   = [&] { return glm::vec3(fv::doc::materialsOf(onlyProp(session))[1].baseColor); };
  const glm::vec3   own   = eye();
  using fv::doc::History;

  // a preset asked for, and a slider's drag begun before it lands, going on after it
  session.applyMaterialPreset(id, "data/blue eyes.duf");
  session.setDials(id, {{"Lift", 0.25f}}, "Set Lift", "dial Lift #1", History::Merge::Gesture);
  while(session.restyling(id))
    ASSERT_TRUE(ui.runNext());
  ASSERT_EQ(eye(), glm::vec3(0, 0, 1));
  session.setDials(id, {{"Lift", 0.5f}}, "Set Lift", "dial Lift #1", History::Merge::Gesture);
  ui.settle(session);
  EXPECT_TRUE(session.takeErrors().empty());

  // the drag is one step, undone whole with the preset kept; the preset is the step before it
  EXPECT_EQ(session.history().undoLabel(), "Set Lift");
  session.undo();
  EXPECT_TRUE(onlyProp(session).shaping->dials.empty());
  EXPECT_EQ(eye(), glm::vec3(0, 0, 1));
  EXPECT_EQ(session.history().undoLabel(), "Eyes blue eyes");
  session.undo();
  EXPECT_EQ(eye(), own);
  EXPECT_EQ(session.history().undoLabel(), added);
  // and each redone as it was
  session.redo();
  session.redo();
  ui.settle(session);
  EXPECT_EQ(onlyProp(session).shaping->dials, (fv::doc::DialValues{{"Lift", 0.5f}}));
  EXPECT_EQ(eye(), glm::vec3(0, 0, 1));
  EXPECT_NEAR(display.scenes.back()->bounds().max.y, 0.05f, 1e-5f);
  EXPECT_EQ(glm::vec3(display.scenes.back()->materials[1].baseColor), glm::vec3(0, 0, 1));
}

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

  // a preset of her own skin alone, the whole of it: her skin, as the old Library chose a skin
  session.applyMaterialPreset(id, "data/green skin.duf");
  ui.settle(session);
  EXPECT_EQ(onlyProp(session).materials->choices.skin, "data/green skin.duf");
  EXPECT_TRUE(onlyProp(session).materials->choices.presets.empty());
  EXPECT_EQ(session.history().undoLabel(), "Skin green skin");
  EXPECT_EQ(glm::vec3(fv::doc::materialsOf(onlyProp(session))[0].baseColor), glm::vec3(0, 1, 0));
  EXPECT_EQ(fv::doc::surfacesOf(onlyProp(session))[0].preset, "data/green skin.duf");  // what set it, for the tab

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

TEST(SessionMaterials, AFilesEditsOfMaterialsTheModelHasntAreKeptThroughASave) {
  const std::string           triangle = writeTriangle().generic_string();
  const std::filesystem::path path     = folder() / "kept.fvscene";
  write(path, R"({"version": 3, "props": [{"id": "p:1", "kind": "model", "name": "triangle", "parent": null, "visible": true,
     "source": {"path": ")"
                  + triangle + R"(", "rel": null, "format": "gltf"},
     "model": {"materials": {"default": {"edits": {"roughness": 0.25, "baseMap": "/Runtime/x.png"}},
       "Jacket#1": {"edits": {"color": "#ff0000"}, "note": "the old app's"}}}}]})");
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.open(path);
  ui.settle(session);
  ASSERT_EQ(session.document().scene->props.size(), 1u);
  const uint32_t id = onlyProp(session).id;
  EXPECT_FLOAT_EQ(fv::doc::materialsOf(onlyProp(session))[0].roughness, 0.25f);
  session.takeErrors();

  // a save with nothing of the materials changed leaves them as the file had them
  session.orbit(10.0f, 0.0f);
  ASSERT_TRUE(session.save(path).empty());
  const auto kept = fv::io::readSceneFile(path);
  ASSERT_TRUE(kept.ok()) << kept.error;
  ASSERT_EQ(kept.props.at(0).materials.size(), 2u);
  {
    std::ifstream     in(path, std::ios::binary);  // closed before the next save writes over it
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    EXPECT_NE(text.find("the old app's"), std::string::npos);
  }

  // an edit of the material it has is written, beside what it can't take
  ASSERT_TRUE(session.setMaterialValues(id, {0}, {{std::string(edit::kRoughness), EditValue(0.5f)}}, "Roughness").empty());
  ASSERT_TRUE(session.save(path).empty());
  const auto edited = fv::io::readSceneFile(path);
  ASSERT_TRUE(edited.ok()) << edited.error;
  const auto& materials = edited.props.at(0).materials;
  const auto  find      = [&](const std::string& key) {
    return std::ranges::find(materials, key, [](const auto& m) { return m.first; });
  };
  ASSERT_NE(find("default"), materials.end());
  EXPECT_EQ(find("default")->second.number(edit::kRoughness), 0.5f);
  EXPECT_EQ(find("default")->second.text(edit::kBaseMap), "/Runtime/x.png");  // a DAZ surface's, kept
  ASSERT_NE(find("Jacket#1"), materials.end());
  EXPECT_TRUE(find("Jacket#1")->second.color(edit::kColor).has_value());
}

TEST(SessionMaterials, ARestyleOutlivesAnOpenThatLeavesTheDocumentAsItWas) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({writeFigure()});
  session.addDazAsset("data/figure.duf", "character");
  ui.settle(session);
  const uint32_t id = onlyProp(session).id;
  session.applyMaterialPreset(id, "data/blue eyes.duf");
  session.open(folder() / "not there.fvscene");  // fails: the document stays, and so does its restyle
  ui.settle(session);
  EXPECT_EQ(session.history().undoLabel(), "Eyes blue eyes");
  EXPECT_EQ(glm::vec3(fv::doc::materialsOf(onlyProp(session))[1].baseColor), glm::vec3(0, 0, 1));
  EXPECT_EQ(session.takeErrors().size(), 1u);  // the open's

  // another document in its place: what was under way for the one before is dropped
  session.applyMaterialPreset(id, "data/green skin.duf");
  session.open(writeTriangle());
  ui.settle(session);
  ASSERT_EQ(session.document().scene->props.size(), 1u);
  EXPECT_EQ(onlyProp(session).kind, fv::doc::Prop::Kind::Model);
  EXPECT_FALSE(session.history().canUndo());
  EXPECT_TRUE(session.takeErrors().empty());
}

TEST(SessionMaterials, ACancelledColourGivesEachSurfaceItsOwnBackAsTheSameStep) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({writeFigure()});
  session.addDazAsset("data/figure.duf", "character");
  ui.settle(session);
  const uint32_t  id    = onlyProp(session).id;
  const glm::vec3 green = glm::vec3(0, 1, 0);
  ASSERT_TRUE(session.setMaterialValues(id, {1}, {{std::string(edit::kColor), EditValue(green)}}, "Eye colour").empty());
  const auto before = session.document().scene;
  // the dialog's picture, on both; then cancelled: the body none, the eye its green
  ASSERT_TRUE(
      session.setMaterialValues(id, {0, 1}, {{std::string(edit::kColor), EditValue(glm::vec3(0, 0, 1))}}, "Base color").empty());
  ASSERT_TRUE(session
                  .setMaterialValuesEach(
                      id, {0, 1}, {{{std::string(edit::kColor), std::nullopt}}, {{std::string(edit::kColor), EditValue(green)}}}, "Base color")
                  .empty());
  EXPECT_FALSE(fv::doc::editsOf(onlyProp(session), 0).has(edit::kColor));
  EXPECT_EQ(fv::doc::editsOf(onlyProp(session), 1).color(edit::kColor), green);
  // one step with the picture's: undone, back to before the dialog
  session.undo();
  EXPECT_EQ(session.document().scene, before);
}

TEST(SessionMaterials, APartsPresetGoesOnThatPartAndTakesThoseLaidOverItUnder) {
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({writeSkinnedFigure()});
  session.addDazAsset("data/four.duf", "character");
  ui.settle(session);
  ASSERT_EQ(session.document().scene->props.size(), 1u);
  const uint32_t id = onlyProp(session).id;
  using Slot        = Session::PresetSlot;

  // eyes that are a skin: refused, nothing changed, and said why
  const auto before = session.document().scene;
  session.applyMaterialPreset(id, "data/tan skin.duf", Slot::Eyes);
  ui.settle(session);
  EXPECT_EQ(session.document().scene, before);
  const auto refused = session.takeErrors();
  ASSERT_EQ(refused.size(), 1u);
  EXPECT_NE(refused[0].find("eyes"), std::string::npos);

  // a skin chosen, a lip gloss over it (a third of her skin: laid over), then another skin: the gloss
  // goes under the new skin, with the skin it was laid over
  session.applyMaterialPreset(id, "data/green skin.duf", Slot::Skin);
  ui.settle(session);
  session.applyMaterialPreset(id, "data/gloss.duf");
  ui.settle(session);
  EXPECT_EQ(onlyProp(session).materials->choices.presetsOver, std::vector<std::string>{"data/gloss.duf"});
  session.applyMaterialPreset(id, "data/tan skin.duf", Slot::Skin);
  ui.settle(session);
  const fv::scene::MaterialChoices& choices = onlyProp(session).materials->choices;
  EXPECT_EQ(choices.skin, "data/tan skin.duf");
  EXPECT_TRUE(choices.presetsOver.empty());
  EXPECT_EQ(choices.presets, std::vector<std::string>{"data/gloss.duf"});
  EXPECT_EQ(glm::vec3(fv::doc::materialsOf(onlyProp(session))[1].baseColor), glm::vec3(0.8f, 0.6f, 0.4f));  // the skin's lips

  // a layered image on her skin is a tattoo; makeup and tattoos refuse what isn't on her skin
  session.applyMaterialPreset(id, "data/gloss.duf", Slot::Layered);
  ui.settle(session);
  EXPECT_EQ(onlyProp(session).materials->choices.tattoos.size(), 1u);
  EXPECT_TRUE(onlyProp(session).materials->choices.presets.empty());  // a tattoo now, not a preset
  session.applyMaterialPreset(id, "data/blue eyes.duf", Slot::Makeup);
  ui.settle(session);
  EXPECT_EQ(session.takeErrors().size(), 1u);
}
