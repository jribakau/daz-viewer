// The session's wardrobe: something put on a figure and taken off as undo steps, without reading the
// figure again; hidden and shown; its colour; its own dials; a pose preset that hides an item; the Material
// tab's edits keeping their surfaces; saved and read back, and an old file's hidden items
#include "engine/session/session.hpp"

#include "engine/daz/editable.hpp"
#include "engine/io/scene_file.hpp"

#include <gtest/gtest.h>
#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>

using fv::session::Display;
using fv::session::Session;
using Json = nlohmann::ordered_json;

namespace {

using namespace std::chrono_literals;

// What the loader and the display hand back for the UI thread, run when the test says, each with the
// thread that handed it back
class UiQueue {
public:
  Session::ToUi poster() {
    return [this](std::function<void()> job) {
      std::lock_guard lock(m_mutex);
      m_jobs.push_back({std::this_thread::get_id(), std::move(job)});
      m_posted.notify_all();
    };
  }
  bool runNext(std::chrono::milliseconds timeout = 10s) {
    return runFirst([](std::thread::id) { return true; }, timeout);
  }
  /// Runs the first job handed back by a thread `from` takes, the others left where they are
  bool runFirst(const std::function<bool(std::thread::id)>& from, std::chrono::milliseconds timeout = 10s) {
    std::function<void()> job;
    {
      std::unique_lock lock(m_mutex);
      const auto       first = [&] { return std::ranges::find_if(m_jobs, [&](const Job& j) { return from(j.from); }); };
      if(!m_posted.wait_for(lock, timeout, [&] { return first() != m_jobs.end(); }))
        return false;
      const auto at = first();
      m_lastFrom    = at->from;
      job           = std::move(at->run);
      m_jobs.erase(at);
    }
    job();
    return true;
  }
  /// The thread that handed back the job run last
  std::thread::id lastFrom() const { return m_lastFrom; }

private:
  struct Job {
    std::thread::id       from;
    std::function<void()> run;
  };
  std::mutex              m_mutex;
  std::condition_variable m_posted;
  std::deque<Job>         m_jobs;
  std::thread::id         m_lastFrom;
};

// The viewport, as the session sees it: the scenes it builds at once, and the picks asked of it
struct FakeDisplay : Display {
  struct Asked {
    std::shared_ptr<const fv::scene::RenderScene> scene;
    std::function<void(Built)>                    done;
  };
  std::vector<Asked>                     scenes;
  std::vector<std::function<void(Pick)>> picks;
  void pick(glm::vec2, std::function<void(Pick)> done) override { picks.push_back(std::move(done)); }
  void setStage(const fv::scene::Stage&) override {}
  void setFraming(const fv::scene::Framing&) override {}
  void setScene(std::shared_ptr<const fv::scene::RenderScene> scene, const fv::scene::Bounds&, std::function<void(Built)> done) override {
    scenes.push_back({std::move(scene), std::move(done)});
  }
  void setEnvironmentImage(std::shared_ptr<const fv::scene::EnvironmentImage>, std::function<void(std::string)> done) override {
    done({});
  }
};

// A folder of the test's own: tests run beside each other write apart
std::filesystem::path folder() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_session_wardrobe"
                                     / testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::create_directories(path);
  return path;
}

// A content library of a figure lying on the floor (two quads along x, the far one its arm's, its skin
// "Skin"); a shirt over the arm (its surface "Cloth", a dial of its own, Loosen Neck); a jacket over it
// (its surface "Cloth" too); a blue for the shirt; a geograft's Remove preset that hides the shirt; and a
// hair whose style a preset sets by its node
std::filesystem::path writeLibrary() {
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
      {"id": "arm", "type": "bone", "parent": "#Fig", "center_point": [{"id": "x", "value": 100}]}],
    "modifier_library": [{"id": "SkinBinding", "skin": {"geometry": "#body", "joints": [
      {"id": "Fig", "node": "#Fig", "node_weights": {"values": [[0, 1], [3, 1]]}},
      {"id": "arm", "node": "#arm", "node_weights": {"values": [[1, 1], [4, 1], [2, 1], [5, 1]]}}]}}]})");
  put("People/Fig.duf", R"({"asset_info": {"type": "figure"}, "scene": {
    "nodes": [{"id": "Fig", "url": "/data/fig/fig.dsf#Fig", "geometries": [{"id": "Fig-1", "url": "/data/fig/fig.dsf#body"}]}],
    "modifiers": [{"id": "SkinBinding", "url": "/data/fig/fig.dsf#SkinBinding"}]}})");
  const auto garment = [&](const std::string& name, float lift) {
    const std::string y = std::to_string(lift);
    put(std::format("data/{0}/{0}.dsf", name), std::format(R"({{"geometry_library": [{{"id": "{0}", "type": "polygon_mesh",
      "vertices": {{"count": 3, "values": [[200, {1}, 0], [150, {1}, 50], [100, {1}, 50]]}},
      "polygon_material_groups": {{"count": 1, "values": ["Cloth"]}}, "polylist": {{"count": 1, "values": [[0, 0, 0, 1, 2]]}}}}],
    "node_library": [{{"id": "{0}", "type": "figure"}}],
    "modifier_library": [{{"id": "SkinBinding", "skin": {{"geometry": "#{0}", "joints": [
      {{"id": "arm", "node": "#arm", "node_weights": {{"values": [[0, 1], [1, 1], [2, 1]]}}}}]}}}}]}})",
                                                           name, y));
    put(std::format("People/Clothing/{}.duf", name), std::format(R"({{"asset_info": {{"type": "wearable"}}, "scene": {{"nodes": [
    {{"id": "{0}", "label": "{0}", "url": "/data/{0}/{0}.dsf#{0}", "geometries": [{{"id": "{0}-1", "url": "/data/{0}/{0}.dsf#{0}"}}]}}],
    "materials": [{{"id": "Cloth", "geometry": "#{0}-1", "groups": ["Cloth"],
      "diffuse": {{"channel": {{"id": "diffuse", "name": "Diffuse Color", "value": [1, 1, 1]}}}}}}]}}}})",
                                                                 name));
  };
  garment("Shirt", 1.0f);
  garment("Jacket", 2.0f);
  put("data/Shirt/Morphs/Test/body_bs_LoosenNeck.dsf", R"({"modifier_library": [
    {"id": "body_bs_LoosenNeck", "name": "body_bs_LoosenNeck", "parent": "#Shirt", "channel": {"id": "value", "value": 0},
     "morph": {"vertex_count": 3, "deltas": {"values": [[1, 0, 5, 0]]}}}]})");
  put("People/Clothing/Shirt Blue.duf",
      R"({"scene": {"animations": [{"url": "name://@selection#materials/Cloth:?diffuse/value", "keys": [[0, [0, 0, 1]]]}]}})");
  put("People/Poses/Shirt Remove.duf", R"({"asset_info": {"type": "preset_pose"}, "scene": {"animations": [
    {"url": "name://@selection/Shirt:?extra/studio_node_channels/channels/Visible/value", "keys": [[0, false]]},
    {"url": "name://Shirt#body_bs_LoosenNeck:?value", "keys": [[0, 0.5]]}]}})");
  // the same over a second, the arm bending as the neck loosens; and an animation of the arm
  put("People/Poses/Shirt Remove Over Time.duf", R"({"asset_info": {"type": "preset_pose"}, "scene": {"animations": [
    {"url": "name://@selection/arm:?rotation/z/value", "keys": [[0, 0], [1, 30]]},
    {"url": "name://@selection/Shirt:?extra/studio_node_channels/channels/Visible/value", "keys": [[0, false]]},
    {"url": "name://Shirt#body_bs_LoosenNeck:?value", "keys": [[0, 0], [1, 0.5]]}]}})");
  put("Animations/Wave.duf", R"({"asset_info": {"type": "preset_pose"}, "scene": {"animations": [
    {"url": "name://@selection/arm:?rotation/z/value", "keys": [[0, 0], [1, 60], [2, 30]]}]}})");
  return library;
}

// Runs what the session hands back, the display building each scene it is asked for, until nothing is on
// its way
void settle(Session& session, FakeDisplay& display, UiQueue& ui) {
  const auto busy = [&] {
    return session.sceneInfo().loading || std::ranges::any_of(session.document().scene->props, [&](const auto& prop) {
             return session.restyling(prop.id);
           });
  };
  for(int jobs = 0; jobs < 200; ++jobs) {
    for(FakeDisplay::Asked& asked : display.scenes)
      if(asked.done)
        std::exchange(asked.done, nullptr)({.triangles = asked.scene->placedTriangleCount()});
    if(!busy())
      return;
    ASSERT_TRUE(ui.runNext());
  }
  FAIL() << "the session never settled";
}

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

// The materials of the scene drawn last, by name, each as many times as it is placed
std::vector<std::string> drawnMaterials(const FakeDisplay& display) {
  std::vector<std::string>      names;
  const fv::scene::RenderScene& scene = *display.scenes.back().scene;
  for(const fv::scene::Placement& placement : scene.placements)
    names.push_back(scene.materials[scene.parts[placement.part].material].name);
  std::ranges::sort(names);
  return names;
}

// The item of a figure the file at `file` put on
const fv::daz::EditableFigure::Item* itemFrom(const fv::doc::Prop& prop, const std::string& label) {
  for(const auto& item : prop.figure->items())
    if(item.label == label)
      return &item;
  return nullptr;
}

std::vector<std::string> takeNotices(Session& session) {
  std::vector<std::string> texts;
  for(Session::Notice& notice : session.takeNotices())
    texts.push_back(std::move(notice.text));
  return texts;
}

// Runs what the session hands back but what thread `held` does, the display building each scene it is
// asked for, until figure `id`'s wear has landed
void landWear(Session& session, FakeDisplay& display, UiQueue& ui, uint32_t id, std::thread::id held) {
  for(int jobs = 0; jobs < 200 && session.dressing(id); ++jobs) {
    for(FakeDisplay::Asked& asked : display.scenes)
      if(asked.done)
        std::exchange(asked.done, nullptr)({.triangles = asked.scene->placedTriangleCount()});
    ASSERT_TRUE(ui.runFirst([held](std::thread::id from) { return from != held; }));
  }
  ASSERT_FALSE(session.dressing(id));
}
}  // namespace

TEST(SessionWardrobe, PutOnAndTakenOffAsUndoStepsWithoutReadingTheFigureAgain) {
  const std::filesystem::path library = writeLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  ASSERT_NE(id, 0u);
  const auto bare = session.document().scene;

  session.putOn(id, "People/Clothing/Shirt.duf");
  EXPECT_TRUE(session.dressing(id));
  EXPECT_TRUE(session.sceneInfo().loading);
  settle(session, display, ui);
  EXPECT_TRUE(session.takeErrors().empty());
  EXPECT_EQ(takeNotices(session), std::vector<std::string>{"Put Shirt on Fig"});
  const fv::doc::Prop& dressed = propOf(session, id);
  ASSERT_EQ(dressed.figure->items().size(), 1u);
  EXPECT_EQ(dressed.figure->items()[0].key, "w1");
  EXPECT_EQ(dressed.figure->items()[0].asset, "People/Clothing/Shirt.duf");
  EXPECT_EQ(session.itemsFrom(id, "people/clothing/shirt.duf"), std::vector<std::string>{"w1"});
  // the figure's body as it was read, shared; the shirt drawn on it
  EXPECT_EQ(dressed.model->vertices.item(0), propOf(session, id).model->vertices.item(0));
  EXPECT_EQ(drawnMaterials(display), (std::vector<std::string>{"Cloth", "Skin"}));
  EXPECT_EQ(session.history().undoLabel(), "Put Shirt on Fig");
  // a jacket over it
  session.putOn(id, "People/Clothing/Jacket.duf");
  settle(session, display, ui);
  ASSERT_EQ(propOf(session, id).figure->items().size(), 2u);
  EXPECT_EQ(propOf(session, id).figure->items()[1].key, "w2");
  EXPECT_EQ(drawnMaterials(display), (std::vector<std::string>{"Cloth", "Cloth", "Skin"}));

  // undone, gone; redone, back
  session.undo();
  settle(session, display, ui);
  EXPECT_EQ(propOf(session, id).figure->items().size(), 1u);
  session.redo();
  settle(session, display, ui);
  EXPECT_EQ(propOf(session, id).figure->items().size(), 2u);

  // the shirt again takes it off, as a second click did
  session.putOn(id, "People/Clothing/Shirt.duf");
  settle(session, display, ui);
  const fv::doc::Prop& off = propOf(session, id);
  ASSERT_EQ(off.figure->items().size(), 1u);
  EXPECT_EQ(off.figure->items()[0].label, "Jacket");
  EXPECT_EQ(off.model->vertices.size(), 2u);
  EXPECT_EQ(session.history().undoLabel(), "Take off Shirt");
  EXPECT_EQ(drawnMaterials(display), (std::vector<std::string>{"Cloth", "Skin"}));
  session.takeOffItems(id, {"w2"});
  settle(session, display, ui);
  EXPECT_TRUE(propOf(session, id).figure->items().empty());
  for(int step = 0; step < 4; ++step)
    session.undo();
  EXPECT_EQ(session.document().scene, bare);
}

TEST(SessionWardrobe, AHiddenItemStaysOnAndIsntDrawn) {
  const std::filesystem::path library = writeLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  session.putOn(id, "People/Clothing/Shirt.duf");
  settle(session, display, ui);
  session.setItemsShown(id, {"w1"}, false);
  EXPECT_EQ(propOf(session, id).hiddenItems, std::vector<std::string>{"w1"});
  EXPECT_EQ(session.history().undoLabel(), "Hide Shirt");
  settle(session, display, ui);
  EXPECT_EQ(drawnMaterials(display), (std::vector<std::string>{"Skin"}));
  EXPECT_EQ(propOf(session, id).figure->items().size(), 1u);  // still on
  session.undo();
  settle(session, display, ui);
  EXPECT_EQ(drawnMaterials(display), (std::vector<std::string>{"Cloth", "Skin"}));

  // a geograft's Remove preset hides what it names; the shirt's own dial set by its node
  session.applyPosePreset(id, "People/Poses/Shirt Remove.duf");
  settle(session, display, ui);
  EXPECT_EQ(propOf(session, id).hiddenItems, std::vector<std::string>{"w1"});
  EXPECT_EQ(propOf(session, id).shaping->dials.at("body_bs_LoosenNeck@w1"), 0.5f);
  EXPECT_EQ(drawnMaterials(display), (std::vector<std::string>{"Skin"}));
  // taken off, its hiding and its dial go with it
  session.takeOffItems(id, {"w1"});
  settle(session, display, ui);
  EXPECT_TRUE(propOf(session, id).hiddenItems.empty());
  EXPECT_FALSE(propOf(session, id).shaping->dials.contains("body_bs_LoosenNeck@w1"));
}

TEST(SessionWardrobe, TheMaterialTabsEditsKeepTheirSurfacesAndAnItemsColourIsAStep) {
  const std::filesystem::path library = writeLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  session.putOn(id, "People/Clothing/Shirt.duf");
  settle(session, display, ui);
  session.putOn(id, "People/Clothing/Jacket.duf");
  settle(session, display, ui);
  // the jacket's cloth (the second "Cloth": "Cloth#1") rougher, the skin red
  ASSERT_EQ(propOf(session, id).model->materials.size(), 3u);
  EXPECT_EQ(session.setMaterialValues(id, {2}, {{"roughness", fv::scene::EditValue(0.9f)}}, "Rougher"), "");
  EXPECT_EQ(session.setMaterialValues(id, {0}, {{"color", fv::scene::EditValue(glm::vec3(1, 0, 0))}}, "Red"), "");
  // the shirt taken off: the jacket's edit goes with its material, which is "Cloth" now
  session.takeOffItems(id, {"w1"});
  settle(session, display, ui);
  const fv::doc::Prop& prop = propOf(session, id);
  ASSERT_EQ(prop.model->materials.size(), 2u);
  EXPECT_EQ(fv::doc::editsOf(prop, 1).number("roughness"), 0.9f);
  EXPECT_TRUE(fv::doc::editsOf(prop, 0).color("color"));
  // put on again: the edits stay on their surfaces
  session.putOn(id, "People/Clothing/Shirt.duf");
  settle(session, display, ui);
  EXPECT_EQ(fv::doc::editsOf(propOf(session, id), 1).number("roughness"), 0.9f);
  EXPECT_FALSE(fv::doc::editsOf(propOf(session, id), 2).has("roughness"));

  // the shirt in blue: its materials made again, a step; as worn again
  const std::string shirt = itemFrom(propOf(session, id), "Shirt")->key;
  session.setItemColor(id, {shirt}, "People/Clothing/Shirt Blue.duf");
  settle(session, display, ui);
  const auto colorOf = [&] { return glm::vec3(fv::doc::materialsOf(propOf(session, id))[2].baseColor); };
  EXPECT_EQ(colorOf(), glm::vec3(0, 0, 1));
  EXPECT_EQ(session.history().undoLabel(), "Colour Shirt: Shirt Blue");
  session.undo();
  EXPECT_EQ(colorOf(), glm::vec3(1, 1, 1));
  session.redo();
  // a garment put on over it keeps it blue
  session.takeOffItems(id, {itemFrom(propOf(session, id), "Jacket")->key});
  settle(session, display, ui);
  EXPECT_EQ(glm::vec3(fv::doc::materialsOf(propOf(session, id))[1].baseColor), glm::vec3(0, 0, 1));
}

TEST(SessionWardrobe, WhatItWearsIsSavedAsTheOldAppSavedItAndReadBack) {
  const std::filesystem::path library = writeLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  const std::filesystem::path path = folder() / "dressed.fvscene";
  {
    Session        session(display, ui.poster());
    const uint32_t id = addFigure(session, display, ui, library);
    session.putOn(id, "People/Clothing/Shirt.duf");
    settle(session, display, ui);
    session.putOn(id, "People/Clothing/Jacket.duf");
    settle(session, display, ui);
    session.setItemsShown(id, {"w2"}, false);
    session.setItemColor(id, {"w1"}, "People/Clothing/Shirt Blue.duf");
    session.setDials(id, {{"body_bs_LoosenNeck@w1", 0.75f}}, "Loosen Neck");
    settle(session, display, ui);
    ASSERT_EQ(session.save(path), "");
  }
  std::ifstream in(path, std::ios::binary);
  const Json    written = Json::parse(in)["props"][0]["figure"];
  ASSERT_EQ(written["worn"].size(), 2u);
  EXPECT_EQ(written["worn"][0],
            Json::parse(R"({"rel": "People/Clothing/Shirt.duf", "visible": true, "label": "Shirt", "id": 1, "key": "w1", "color": "People/Clothing/Shirt Blue.duf"})"));
  EXPECT_EQ(written["worn"][1],
            Json::parse(R"({"rel": "People/Clothing/Jacket.duf", "visible": false, "label": "Jacket", "id": 2, "key": "w2"})"));
  EXPECT_EQ(written["morphs"]["body_bs_LoosenNeck@w1"], 0.75);

  Session session(display, ui.poster());
  session.setContentLibrary({library});
  session.setViewSize(800, 600);
  session.open(path);
  settle(session, display, ui);
  EXPECT_TRUE(session.takeErrors().empty());
  const fv::doc::Prop& prop = session.document().scene->props.at(0);
  ASSERT_EQ(prop.figure->items().size(), 2u);
  EXPECT_EQ(prop.figure->items()[1].key, "w2");
  EXPECT_EQ(prop.hiddenItems, std::vector<std::string>{"w2"});
  EXPECT_EQ(prop.shaping->dials.at("body_bs_LoosenNeck@w1"), 0.75f);
  EXPECT_EQ(glm::vec3(fv::doc::materialsOf(prop)[1].baseColor), glm::vec3(0, 0, 1));
  EXPECT_EQ(drawnMaterials(display), (std::vector<std::string>{"Cloth", "Skin"}));
  EXPECT_FALSE(session.modified());
}

TEST(SessionWardrobe, AnOldFilesHiddenItemIsOnSoItsSurfacesKeysAreAsTheOldAppCountedThem) {
  const std::filesystem::path library = writeLibrary();
  const std::filesystem::path path    = folder() / "old.fvscene";
  // the shirt hidden, the jacket's cloth ("Cloth#1", the second of the name) edited, a file that isn't
  // in the library; no keys, no numbers
  std::ofstream(path, std::ios::binary) << R"({"version": 3, "app": "Figure Viewer", "props": [
    {"id": "p:1", "kind": "character", "name": "Fig", "parent": null, "visible": true,
     "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "e": [0, 0, 0], "s": [1, 1, 1]},
     "source": {"path": null, "rel": "People/Fig.duf", "format": "duf"},
     "figure": {"worn": [{"rel": "People/Clothing/Shirt.duf", "visible": false, "label": "Shirt"},
                         {"rel": "People/Clothing/Jacket.duf", "visible": true, "label": "Jacket", "cloth": {"on": false, "strength": 1}},
                         {"rel": "People/Clothing/Gone.duf", "visible": true, "label": "Gone"}],
                "morphs": {}, "pose": [], "materialPresets": [],
                "materials": {"Cloth#1": {"edits": {"roughness": 0.25}}}}}]})";
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({library});
  session.setViewSize(800, 600);
  session.open(path);
  settle(session, display, ui);
  (void)session.takeErrors();
  const fv::doc::Prop& prop = session.document().scene->props.at(0);
  ASSERT_EQ(prop.figure->items().size(), 2u);
  const auto* shirt  = itemFrom(prop, "Shirt");
  const auto* jacket = itemFrom(prop, "Jacket");
  ASSERT_TRUE(shirt && jacket);
  EXPECT_EQ(prop.hiddenItems, std::vector<std::string>{shirt->key});
  ASSERT_EQ(prop.unworn.size(), 1u);
  EXPECT_EQ(prop.unworn[0].identity, "people/clothing/gone.duf|Gone");
  EXPECT_EQ(fv::doc::editsOf(prop, jacket->materials[0]).number("roughness"), 0.25f);
  EXPECT_FALSE(fv::doc::editsOf(prop, shirt->materials[0]).has("roughness"));
  EXPECT_EQ(drawnMaterials(display), (std::vector<std::string>{"Cloth", "Skin"}));

  // shown, and saved: each entry over its own, what this app doesn't read of it kept, the one it
  // couldn't put on kept as it was
  session.setItemsShown(prop.id, {shirt->key}, true);
  ASSERT_EQ(session.save(path), "");
  std::ifstream in(path, std::ios::binary);
  const Json    worn = Json::parse(in)["props"][0]["figure"]["worn"];
  ASSERT_EQ(worn.size(), 3u);
  EXPECT_EQ(worn[0]["visible"], true);
  EXPECT_EQ(worn[1]["cloth"]["on"], false);
  EXPECT_EQ(worn[1]["key"], jacket->key);
  EXPECT_EQ(worn[2], Json::parse(R"({"rel": "People/Clothing/Gone.duf", "visible": true, "label": "Gone"})"));
}

TEST(SessionWardrobe, AColourAskedForWhileSomethingGoesOnIsMadeAgainNotLost) {
  const std::filesystem::path library = writeLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  session.putOn(id, "People/Clothing/Shirt.duf");
  settle(session, display, ui);
  // the jacket going on (on the restyler), and the shirt's colour asked for behind it: the jacket lands
  // first, a figure the colour wasn't made for, which it is made again for
  session.putOn(id, "People/Clothing/Jacket.duf");
  session.setItemColor(id, {"w1"}, "People/Clothing/Shirt Blue.duf");
  settle(session, display, ui);
  EXPECT_TRUE(session.takeErrors().empty());
  const fv::doc::Prop& prop = propOf(session, id);
  ASSERT_EQ(prop.figure->items().size(), 2u);
  ASSERT_TRUE(prop.materials);
  EXPECT_EQ(prop.materials->choices.colors,
            (std::vector<std::pair<std::string, std::string>>{{"w1", "People/Clothing/Shirt Blue.duf"}}));
  EXPECT_EQ(glm::vec3(fv::doc::materialsOf(prop)[1].baseColor), glm::vec3(0, 0, 1));
  EXPECT_EQ(session.history().undoLabel(), "Colour Shirt: Shirt Blue");
}

TEST(SessionWardrobe, SomethingPutOnInAColourIsOneStepAndAHiddenItemIsntOnTheGpu) {
  const std::filesystem::path library = writeLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id   = addFigure(session, display, ui, library);
  const auto                  bare = session.document().scene;
  session.putOn(id, "People/Clothing/Shirt.duf", "People/Clothing/Shirt Blue.duf");
  settle(session, display, ui);
  EXPECT_TRUE(session.takeErrors().empty());
  const fv::doc::Prop& prop = propOf(session, id);
  ASSERT_EQ(prop.figure->items().size(), 1u);
  EXPECT_EQ(glm::vec3(fv::doc::materialsOf(prop)[1].baseColor), glm::vec3(0, 0, 1));
  EXPECT_EQ(session.history().undoLabel(), "Put Shirt on Fig in Shirt Blue");
  // worn already: the colour goes on it, not off
  session.putOn(id, "People/Clothing/Shirt.duf", "");
  settle(session, display, ui);
  EXPECT_EQ(propOf(session, id).figure->items().size(), 0u);  // "" is no colour: a second click takes it off
  session.undo();
  // hidden, its vertex sets aren't put in the scene drawn
  session.setItemsShown(id, {"w1"}, false);
  settle(session, display, ui);
  EXPECT_EQ(display.scenes.back().scene->vertices.size(), 1u);
  session.undo();
  session.undo();
  EXPECT_EQ(session.document().scene, bare);
}

TEST(SessionWardrobe, StepsFarBackShareAModelOfEachFigureThePropWas) {
  const std::filesystem::path library = writeLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  session.putOn(id, "People/Clothing/Shirt.duf");
  settle(session, display, ui);
  const auto    dressed = propOf(session, id).model;  // the farthest step with the shirt on
  constexpr int kSteps  = 8;
  for(int step = 1; step <= kSteps; ++step) {
    session.setDials(id, {{"body_bs_LoosenNeck@w1", 0.1f * float(step)}}, "Loosen Neck");
    settle(session, display, ui);
  }
  // going back: the nearest steps have their own models, those further back share the one the shirt
  // went on with (the step before the shirt is another figure's, which they don't wait for)
  std::vector<std::shared_ptr<const fv::scene::Model>> models;
  for(int step = 1; step < kSteps; ++step) {
    session.undo();
    models.push_back(propOf(session, id).model);
  }
  constexpr size_t kNear = 4;  // Session's kShapedSteps
  for(size_t i = kNear; i < models.size(); ++i)
    EXPECT_EQ(models[i], dressed) << i;
}

TEST(SessionWardrobe, AFilesItemItCouldntPutOnKeepsItsKeyAndNumberAndItsPlace) {
  const std::filesystem::path library = writeLibrary();
  const std::filesystem::path path    = folder() / "unworn.fvscene";
  std::ofstream(path, std::ios::binary) << R"({"version": 3, "app": "Figure Viewer", "props": [
    {"id": "p:1", "kind": "character", "name": "Fig", "parent": null, "visible": true,
     "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "e": [0, 0, 0], "s": [1, 1, 1]},
     "source": {"path": null, "rel": "People/Fig.duf", "format": "duf"},
     "figure": {"worn": [{"rel": "People/Clothing/Gone.duf", "visible": true, "label": "Gone", "id": 9, "key": "w2", "tight": 0.4},
                         {"rel": "People/Clothing/Shirt.duf", "visible": true, "label": "Shirt", "id": 3, "key": "w1"}],
                "morphs": {}, "pose": [], "materialPresets": []}}]})";
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({library});
  session.setViewSize(800, 600);
  session.open(path);
  settle(session, display, ui);
  (void)session.takeErrors();
  const uint32_t id = session.document().scene->props.at(0).id;
  // the jacket put on: not the gone file's key or number
  session.putOn(id, "People/Clothing/Jacket.duf");
  settle(session, display, ui);
  const fv::daz::EditableFigure::Item* jacket = itemFrom(propOf(session, id), "Jacket");
  ASSERT_TRUE(jacket);
  EXPECT_EQ(jacket->key, "w3");
  EXPECT_EQ(jacket->id, 10);
  // saved: the gone one as it was and where it was, the jacket a record of its own after them
  ASSERT_EQ(session.save(path), "");
  std::ifstream in(path, std::ios::binary);
  const Json    worn = Json::parse(in)["props"][0]["figure"]["worn"];
  ASSERT_EQ(worn.size(), 3u);
  EXPECT_EQ(worn[0]["rel"], "People/Clothing/Gone.duf");
  EXPECT_EQ(worn[0]["tight"], 0.4);
  EXPECT_EQ(worn[1]["key"], "w1");
  EXPECT_EQ(worn[2]["key"], "w3");
  EXPECT_FALSE(worn[2].contains("tight"));
}

TEST(SessionWardrobe, AWearAfterAFilesPresetWasTakenOffDoesntBringItBack) {
  const std::filesystem::path library = writeLibrary();
  std::ofstream(library / "People/Skin Red.duf", std::ios::binary)
      << R"({"scene": {"animations": [{"url": "name://@selection#materials/Skin:?diffuse/value", "keys": [[0, [1, 0, 0]]]}]}})";
  const std::filesystem::path path = folder() / "red.fvscene";
  std::ofstream(path, std::ios::binary) << R"({"version": 3, "app": "Figure Viewer", "props": [
    {"id": "p:1", "kind": "character", "name": "Fig", "parent": null, "visible": true,
     "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "e": [0, 0, 0], "s": [1, 1, 1]},
     "source": {"path": null, "rel": "People/Fig.duf", "format": "duf"},
     "figure": {"worn": [], "morphs": {}, "pose": [], "materialPresets": ["People/Skin Red.duf"]}}]})";
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({library});
  session.setViewSize(800, 600);
  session.open(path);
  settle(session, display, ui);
  const uint32_t id     = session.document().scene->props.at(0).id;
  const auto     skinOf = [&] { return glm::vec3(fv::doc::materialsOf(propOf(session, id))[0].baseColor); };
  EXPECT_EQ(skinOf(), glm::vec3(1, 0, 0));  // read with it
  session.removeMaterialPreset(id, "People/Skin Red.duf");
  settle(session, display, ui);
  EXPECT_EQ(skinOf(), glm::vec3(1));
  // the model's own materials were read with it: a wear makes them again without it
  session.putOn(id, "People/Clothing/Shirt.duf");
  settle(session, display, ui);
  EXPECT_TRUE(session.takeErrors().empty());
  EXPECT_EQ(skinOf(), glm::vec3(1));
}

TEST(SessionWardrobe, AFilesAnimationReadAsSomethingGoesOnIsReadOntoTheFigureWearingIt) {
  const std::filesystem::path library = writeLibrary();
  const std::filesystem::path path    = folder() / "waving.fvscene";
  {
    FakeDisplay    display;
    UiQueue        ui;
    Session        session(display, ui.poster());
    const uint32_t id = addFigure(session, display, ui, library);
    session.applyPosePreset(id, "Animations/Wave.duf");
    settle(session, display, ui);
    ASSERT_TRUE(propOf(session, id).animation && propOf(session, id).animation->figure);
    ASSERT_TRUE(session.save(path).empty());
  }
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({library});
  session.setViewSize(800, 600);
  session.open(path);
  ASSERT_TRUE(ui.runNext());  // read on the loader: the figure, and its animation asked of the loader
  const std::thread::id loader = ui.lastFrom();
  ASSERT_EQ(session.document().scene->props.size(), 1u);
  const uint32_t id = session.document().scene->props[0].id;
  ASSERT_TRUE(session.readingAnimation(id));
  // a shirt put on lands before the animation's read does: the figure is another, of the same body
  session.putOn(id, "People/Clothing/Shirt.duf");
  landWear(session, display, ui, id, loader);
  ASSERT_EQ(propOf(session, id).figure->items().size(), 1u);
  EXPECT_FALSE(propOf(session, id).animation->figure->clip);
  settle(session, display, ui);
  EXPECT_TRUE(session.takeErrors().empty());
  const fv::doc::Prop& prop = propOf(session, id);
  ASSERT_TRUE(prop.animation && prop.animation->figure);
  EXPECT_TRUE(prop.animation->figure->clip);
  EXPECT_FALSE(session.readingAnimation(id));
  // and the version from before the shirt too
  session.undo();
  settle(session, display, ui);
  EXPECT_TRUE(propOf(session, id).figure->items().empty());
  EXPECT_TRUE(propOf(session, id).animation->figure->clip);
}

TEST(SessionWardrobe, AnAnimationAndAPosePresetReadAsSomethingGoesOnGoOnTheFigureWearingIt) {
  const std::filesystem::path library = writeLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  session.setContentLibrary({library});
  session.setViewSize(800, 600);
  session.addDazAsset("People/Fig.duf", "character");
  ASSERT_TRUE(ui.runNext());  // read on the loader
  const std::thread::id loader = ui.lastFrom();
  settle(session, display, ui);
  const uint32_t id = session.document().scene->props[0].id;
  // imported, then a shirt put on that lands first: it plays on the figure wearing the shirt
  session.openAnimation(id, "Animations/Wave.duf");
  session.putOn(id, "People/Clothing/Shirt.duf");
  landWear(session, display, ui, id, loader);
  settle(session, display, ui);
  EXPECT_TRUE(session.takeErrors().empty());
  ASSERT_TRUE(propOf(session, id).animation && propOf(session, id).animation->figure);
  EXPECT_TRUE(propOf(session, id).animation->figure->clip);
  EXPECT_EQ(propOf(session, id).figure->items().size(), 1u);
  EXPECT_EQ(session.history().undoLabel(), "Put Wave on Fig");
  // a pose preset over time, the jacket landing first: held, the shirt hidden, its neck loosened
  session.applyPosePreset(id, "People/Poses/Shirt Remove Over Time.duf");
  session.putOn(id, "People/Clothing/Jacket.duf");
  landWear(session, display, ui, id, loader);
  takeNotices(session);
  settle(session, display, ui);
  EXPECT_TRUE(session.takeErrors().empty());
  const fv::doc::Prop& prop = propOf(session, id);
  EXPECT_EQ(prop.figure->items().size(), 2u);
  ASSERT_TRUE(prop.animation && prop.animation->figure && prop.animation->figure->clip);
  EXPECT_EQ(prop.animation->figure->name, "Shirt Remove Over Time");
  EXPECT_EQ(prop.hiddenItems, std::vector<std::string>{"w1"});
  EXPECT_EQ(prop.shaping->dials.at("body_bs_LoosenNeck@w1"), 0.5f);
}

TEST(SessionWardrobe, APosePresetOverTimeHidesWhatItHidesAndSetsWhatItsWornItemsDialsAre) {
  const std::filesystem::path library = writeLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  session.putOn(id, "People/Clothing/Shirt.duf");
  settle(session, display, ui);
  takeNotices(session);
  // held at its end, as an animation of the figure, the shirt's visibility and its dial with it
  session.applyPosePreset(id, "People/Poses/Shirt Remove Over Time.duf");
  settle(session, display, ui);
  EXPECT_TRUE(session.takeErrors().empty());
  const fv::doc::Prop& held = propOf(session, id);
  ASSERT_TRUE(held.animation && held.animation->figure && held.animation->figure->clip);
  EXPECT_EQ(held.hiddenItems, std::vector<std::string>{"w1"});
  EXPECT_EQ(held.shaping->dials.at("body_bs_LoosenNeck@w1"), 0.5f);
  EXPECT_EQ(drawnMaterials(display), (std::vector<std::string>{"Skin"}));
  const std::vector<std::string> notices = takeNotices(session);
  ASSERT_EQ(notices.size(), 1u);
  EXPECT_EQ(notices[0].find("skipped"), std::string::npos) << notices[0];
  EXPECT_NE(notices[0].find("at its last frame"), std::string::npos) << notices[0];
  // one step: undone, the shirt shows again
  EXPECT_EQ(session.history().undoLabel(), "Put Shirt Remove Over Time on Fig");
  session.undo();
  settle(session, display, ui);
  EXPECT_TRUE(propOf(session, id).hiddenItems.empty());
  EXPECT_FALSE(propOf(session, id).shaping->dials.contains("body_bs_LoosenNeck@w1"));
}

TEST(SessionWardrobe, APickOfTheSceneDrawnBeforeATakeOffLandedIsOfTheSamePartNow) {
  const std::filesystem::path library = writeLibrary();
  FakeDisplay                 display;
  UiQueue                     ui;
  Session                     session(display, ui.poster());
  const uint32_t              id = addFigure(session, display, ui, library);
  session.putOn(id, "People/Clothing/Shirt.duf");
  settle(session, display, ui);
  session.putOn(id, "People/Clothing/Jacket.duf");
  settle(session, display, ui);
  const auto* jacket = itemFrom(propOf(session, id), "Jacket");
  ASSERT_TRUE(jacket && !jacket->parts.empty());
  const uint32_t drawnPart = jacket->parts.front();
  const uint32_t shirtPart = itemFrom(propOf(session, id), "Shirt")->parts.front();
  // the shirt taken off: the document's parts numbered anew, the scene drawn still the one before it
  session.takeOffItems(id, {"w1"});
  for(int jobs = 0; jobs < 200 && session.dressing(id); ++jobs)
    ASSERT_TRUE(ui.runNext());
  ASSERT_FALSE(session.dressing(id));
  const uint32_t nowPart = itemFrom(propOf(session, id), "Jacket")->parts.front();
  ASSERT_NE(nowPart, drawnPart);
  const auto pickPart = [&](uint32_t part) {
    const uint32_t picks = session.pickCount();
    display.picks.clear();
    session.pickAt({0.5f, 0.5f});
    ASSERT_EQ(display.picks.size(), 1u);
    display.picks[0]({.hit = true, .prop = id, .part = part});
    for(int jobs = 0; jobs < 20 && session.pickCount() == picks; ++jobs)
      ASSERT_TRUE(ui.runNext());
  };
  // the jacket clicked as drawn: the jacket's part now; the body's stays the body's
  pickPart(drawnPart);
  EXPECT_EQ(session.selected(), id);
  EXPECT_EQ(session.selectedPart(), std::optional(nowPart));
  const fv::doc::Prop& now = propOf(session, id);
  EXPECT_EQ(now.model->materials[now.model->parts[*session.selectedPart()].material].name, "Cloth");
  pickPart(0);
  EXPECT_EQ(session.selectedPart(), std::optional(0u));
  // the shirt clicked as drawn: gone, the figure picked without a part
  pickPart(shirtPart);
  EXPECT_EQ(session.selected(), id);
  EXPECT_FALSE(session.selectedPart());
  // once the scene without it is drawn, a pick is of the parts as they are
  settle(session, display, ui);
  pickPart(nowPart);
  EXPECT_EQ(session.selectedPart(), std::optional(nowPart));
}

// With FV_DAZ_LIBRARY naming a content folder: Leyla 9 with a hair put on, hidden, shown again by an undo,
// taken off and put back on by an undo, each version flattened on the last: every scene sent fit to draw,
// what the hidden hair drew kept apart while it hides, and shown again as it was
TEST(SessionWardrobe, RealLibrarysLeylaWearsAHairHidesItAndTakesItOffEachDrawnOnTheOneBefore) {
  char*  variable = nullptr;
  size_t length   = 0;
  if(_dupenv_s(&variable, &length, "FV_DAZ_LIBRARY") != 0 || !variable)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  const std::filesystem::path root(std::u8string(reinterpret_cast<const char8_t*>(variable)));
  std::free(variable);
  constexpr char kHair[] = "People/Genesis 9/Hair/DAZ 3D/Megan Straight Hair/Megan Straight Hair.duf";
  if(!std::filesystem::exists(root / kHair))
    GTEST_SKIP() << kHair << " isn't in the content library";
  FakeDisplay display;
  UiQueue     ui;
  Session     session(display, ui.poster());
  session.setContentLibrary({root});
  session.setViewSize(800, 600);
  // as settle(), but a figure of the real library takes longer to read than its jobs' wait
  const auto settleLong = [&] {
    for(int jobs = 0; jobs < 400; ++jobs) {
      for(FakeDisplay::Asked& asked : display.scenes)
        if(asked.done)
          std::exchange(asked.done, nullptr)({.triangles = asked.scene->placedTriangleCount()});
      const bool busy = session.sceneInfo().loading || std::ranges::any_of(session.document().scene->props, [&](const auto& p) {
                          return session.restyling(p.id) || session.dressing(p.id);
                        });
      if(!busy)
        return;
      ASSERT_TRUE(ui.runNext(120s));
    }
    FAIL() << "the session never settled";
  };
  session.open(std::filesystem::path(__FILE__).parent_path() / "../../../samples/Leyla 9.fvscene");
  settleLong();
  ASSERT_TRUE(session.takeErrors().empty());
  const auto figure =
      std::ranges::find_if(session.document().scene->props, [](const auto& p) { return p.figure != nullptr; });
  ASSERT_NE(figure, session.document().scene->props.end());
  const uint32_t id   = figure->id;
  const auto     sent = [&]() -> const fv::scene::RenderScene& { return *display.scenes.back().scene; };
  const auto     fit  = [&](const char* step) { EXPECT_EQ(sent().firstProblem(), "") << step; };

  session.putOn(id, kHair);
  settleLong();
  ASSERT_TRUE(session.takeErrors().empty());
  fit("put on");
  const std::vector<std::string> keys = session.itemsFrom(id, kHair);
  ASSERT_FALSE(keys.empty());
  const auto dressed = display.scenes.back().scene;

  session.setItemsShown(id, keys, false);
  settleLong();
  fit("hidden");
  EXPECT_LT(sent().vertices.size(), dressed->vertices.size());
  EXPECT_EQ(sent().vertices.size() + sent().hidden.vertices.size(), dressed->vertices.size());

  session.undo();
  settleLong();
  fit("shown again");
  ASSERT_EQ(sent().vertices.size(), dressed->vertices.size());
  for(size_t set = 0; set < dressed->vertices.size(); ++set)
    EXPECT_EQ(sent().vertices.item(set), dressed->vertices.item(set)) << "set " << set;

  session.takeOffItems(id, keys);
  settleLong();
  fit("taken off");
  EXPECT_TRUE(session.itemsFrom(id, kHair).empty());

  session.undo();
  settleLong();
  fit("put back on");
  EXPECT_EQ(sent().vertices.size(), dressed->vertices.size());
  EXPECT_FALSE(session.itemsFrom(id, kHair).empty());
  EXPECT_TRUE(session.takeErrors().empty());
}
