#include "engine/core/cancel.hpp"
#include "engine/daz/figure.hpp"
#include "engine/daz/follow.hpp"
#include "engine/io/gltf_export.hpp"
#include "engine/io/gltf_import.hpp"
#include "engine/scene/strands.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <numbers>

using fv::daz::AssetRequest;
using fv::daz::AssetStore;
using fv::daz::Library;
using fv::daz::loadAsset;

namespace {
// A content folder of the test's own: tests run beside each other write their files apart
std::filesystem::path library() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_daz_figure"
                                     / testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::create_directories(path / "data");
  return path;
}
void write(const std::string& file, const std::string& text) {
  const std::filesystem::path path = library() / file;
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

// A figure's asset: a geometry of two quads in two material groups, and a UV set; and a scene that
// puts it on and gives one group a material
void writeFigure() {
  write("data/figure.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 6, "values": [[0, 0, 0], [100, 0, 0], [200, 0, 0], [0, 0, 100], [100, 0, 100], [200, 0, 100]]},
      "polygon_material_groups": {"count": 2, "values": ["Skin", "Nails"]},
      "polylist": {"count": 2, "values": [[0, 0, 0, 3, 4, 1], [0, 1, 1, 4, 5, 2]]},
      "default_uv_set": "/data/figure.dsf#uvs"}],
    "uv_set_library": [{"id": "uvs", "uvs": {"count": 6, "values": [[0, 0], [0.5, 0], [1, 0], [0, 1], [0.5, 1], [1, 1]]},
      "polygon_vertex_indices": []}],
    "node_library": [{"id": "Figure", "type": "figure"}]})");
  write("data/figure.duf", R"({"scene": {
    "nodes": [{"id": "Figure", "url": "/data/figure.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/figure.dsf#body"}]}],
    "materials": [{"id": "Skin", "geometry": "#Figure-1", "groups": ["Skin"],
      "diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color", "value": [1, 0, 0]}}}]}})");
}

// The content folder FV_DAZ_LIBRARY names, for the tests that read a real library; none without it
std::optional<std::filesystem::path> realLibrary() {
  char*  variable = nullptr;
  size_t length   = 0;
  if(_dupenv_s(&variable, &length, "FV_DAZ_LIBRARY") != 0 || !variable)
    return std::nullopt;
  const std::u8string root(reinterpret_cast<const char8_t*>(variable));
  std::free(variable);
  return std::filesystem::path(root);
}

// How many of the model's bones the character file at `asset` previews, and how far the furthest
// stands from where its preview has it (each bone's rest: its nodes' moves to it), metres
std::pair<size_t, float> furthestFromPreview(AssetStore& store, const std::string& asset, const fv::scene::Model& model) {
  std::vector<glm::vec3> at(model.nodes.size());
  for(size_t n = 0; n < model.nodes.size(); ++n)
    at[n] = (model.nodes[n].parent ? at[*model.nodes[n].parent] : glm::vec3(0.0f)) + glm::vec3(model.nodes[n].local[3]);
  const auto character = store.file(asset);
  float      furthest  = 0.0f;
  size_t     compared  = 0;
  if(!character)
    return {0, 0.0f};
  for(const auto node : (*character)->root().at_key("scene").at_key("nodes").get_array().value_unsafe()) {
    const auto preview = fv::daz::member(node, "preview");
    const auto center  = preview ? fv::daz::member(*preview, "center_point") : std::nullopt;
    const auto bone    = std::ranges::find(model.nodes, fv::daz::textOf(node, "id"), &fv::scene::Node::name);
    if(!center || bone == model.nodes.end())
      continue;
    glm::vec3 file(0.0f);
    for(glm::length_t a = 0; a < 3; ++a)
      file[a] = float(center->at(size_t(a)).get_double().value_unsafe()) * 0.01f;
    furthest = std::max(furthest, glm::distance(file, at[size_t(bone - model.nodes.begin())]));
    ++compared;
  }
  return {compared, furthest};
}

// Each of a Genesis 9 model's eyes' middle (the box of its eyes' vertices on its side) from its joint
std::array<glm::vec3, 2> eyesOffJoints(const fv::scene::Model& model) {
  std::vector<glm::vec3> at(model.nodes.size());
  for(size_t n = 0; n < model.nodes.size(); ++n)
    at[n] = (model.nodes[n].parent ? at[*model.nodes[n].parent] : glm::vec3(0.0f)) + glm::vec3(model.nodes[n].local[3]);
  std::array<glm::vec3, 2> out{};
  for(size_t e = 0; e < out.size(); ++e) {
    const float side  = e == 0 ? 1.0f : -1.0f;
    const auto  joint = std::ranges::find(model.nodes, e == 0 ? "l_eye" : "r_eye", &fv::scene::Node::name);
    if(joint == model.nodes.end())
      continue;
    glm::vec3 lo(1e9f), hi(-1e9f);
    for(const auto& part : model.parts)
      if(const std::string& name = model.materials[part.material].name;
         (name.starts_with("Eye") && !name.starts_with("Eyebrow") && !name.starts_with("Eyelash"))
         || name.starts_with("Iris") || name.starts_with("Pupil") || name.starts_with("Sclera"))
        for(const uint32_t i : part.indices)
          if(const glm::vec3& p = model.vertices[part.vertices].vertices.positions[i]; p.x * side > 0.0f) {
            lo = glm::min(lo, p);
            hi = glm::max(hi, p);
          }
    out[e] = (lo + hi) * 0.5f - at[size_t(joint - model.nodes.begin())];
  }
  return out;
}

// A figure with an arm: two quads, its skin weighting the far one to the arm
void writeRigged() {
  write("data/rigged.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 6, "values": [[0, 0, 0], [100, 0, 0], [200, 0, 0], [0, 0, 100], [100, 0, 100], [200, 0, 100]]},
      "polygon_material_groups": {"count": 1, "values": ["Skin"]},
      "polylist": {"count": 2, "values": [[0, 0, 0, 3, 4, 1], [0, 0, 1, 4, 5, 2]]}}],
    "node_library": [{"id": "Figure", "type": "figure"},
      {"id": "arm", "type": "bone", "parent": "#Figure", "center_point": [{"id": "x", "value": 100}]}],
    "modifier_library": [{"id": "SkinBinding", "skin": {"geometry": "#body", "joints": [
      {"id": "Figure", "node": "#Figure", "node_weights": {"values": [[0, 1], [3, 1], [1, 1], [4, 1]]}},
      {"id": "arm", "node": "#arm", "node_weights": {"values": [[1, 1], [4, 1], [2, 1], [5, 1]]}}]}}]})");
}
}  // namespace

TEST(DazFigure, ASceneNodesGeometryIsItsModelInMetresAPartAGroup) {
  writeFigure();
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, {.asset = "data/figure.duf", .worn = {{.asset = "data/missing.duf"}}});
  ASSERT_TRUE(loaded) << loaded.error();
  const fv::scene::Model& model = loaded->model;
  EXPECT_EQ(model.name, "figure");
  ASSERT_EQ(model.parts.size(), 2u);
  ASSERT_EQ(model.vertices.size(), 1u);
  EXPECT_EQ(model.vertices[0].vertices.texCoords.size(), model.vertices[0].vertices.positions.size());
  float widest = 0.0f;
  for(const glm::vec3& p : model.vertices[0].vertices.positions)
    widest = std::max(widest, p.x);
  EXPECT_FLOAT_EQ(widest, 2.0f);
  // the scene's material for Skin; Nails, which it gives none, a plain one
  EXPECT_EQ(model.materials[model.parts[0].material].baseColor, glm::vec4(1, 0, 0, 1));
  EXPECT_EQ(model.materials[model.parts[1].material].name, "Nails");
  // the worn item that isn't there is a note, not a failure
  ASSERT_EQ(loaded->notes.size(), 1u);
  EXPECT_NE(loaded->notes[0].find("missing.duf"), std::string::npos) << loaded->notes[0];
}

TEST(DazFigure, ALoadAskedToStopStopsAsCancelledAndLetsItsFilesGo) {
  writeFigure();
  AssetStore       store(Library({library()}));
  std::stop_source stop;
  stop.request_stop();
  EXPECT_THROW((void)loadAsset(store, {.asset = "data/figure.duf"}, {.stop = stop.get_token()}), fv::core::Cancelled);
  // the store is as it was: the same asset loads whole after it
  EXPECT_TRUE(loadAsset(store, {.asset = "data/figure.duf"}));
}

// A character whose post-load script puts a material preset on the eyes it loads, as Genesis 9's
// characters do (its path written from the library's root), wearing those eyes in a colour of their
// own, with a preset over the figure
TEST(DazFigure, PresetsGoOnAsTheCharactersScriptAndTheSceneFilePutThem) {
  writeFigure();
  write("data/character.duf", R"({"scene": {
    "nodes": [{"id": "Figure", "url": "/data/figure.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/figure.dsf#body"}]}],
    "materials": [{"id": "Skin", "geometry": "#Figure-1", "groups": ["Skin"],
      "diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color", "value": [1, 0, 0]}}}],
    "extra": [{"type": "scene_post_load_script", "settings": {"PostLoadAddons": {"type": "settings", "value": {
      "Follower/Attachment/Head/Face/Eyes": {"type": "settings", "value": {"AssetName": "Eyes", "AssetFile": "data/Eyes.duf",
        "Presets": {"type": "settings", "value": {"Mat": {"type": "settings", "value": {"PresetFile": "/data/eyes MAT.duf"}}}}}}}}}}]}})");
  write("data/eyes.duf", R"({"scene": {
    "nodes": [{"id": "Eyes-7", "name": "Eyes", "url": "/data/figure.dsf#Figure", "geometries": [{"id": "Eyes-1", "url": "/data/figure.dsf#body"}]}]}})");
  write("data/eyes MAT.duf", R"({"scene": {"animations": [
    {"url": "Eyes#materials/Skin:?diffuse/value", "keys": [[0, [0, 0, 1]]]},
    {"url": "Eyes#materials/Nails:?diffuse/value", "keys": [[0, [0, 0, 1]]]}]}})");
  write("data/hazel.duf", R"({"scene": {"animations": [{"url": "Eyes#materials/Nails:?diffuse/value", "keys": [[0, [0, 1, 0]]]}]}})");
  write("data/nails.duf", R"({"scene": {"animations": [{"url": "name://@selection#materials/Nails:?diffuse/value", "keys": [[0, [1, 1, 0]]]}]}})");
  AssetStore         store(Library({library()}));
  const AssetRequest request{.asset   = "data/character.duf",
                             .worn    = {{.asset = "data/eyes.duf", .color = "data/hazel.duf"}},
                             .presets = {"data/nails.duf"}};
  const auto         loaded = loadAsset(store, request);
  ASSERT_TRUE(loaded) << loaded.error();
  EXPECT_TRUE(loaded->notes.empty()) << loaded->notes[0];
  const fv::scene::Model& model = loaded->model;
  ASSERT_EQ(model.parts.size(), 4u);  // the figure's skin and nails, then the eyes'
  const auto colorOf = [&](size_t part) { return glm::vec3(model.materials[model.parts[part].material].baseColor); };
  EXPECT_EQ(colorOf(0), glm::vec3(1, 0, 0));  // the character's own
  EXPECT_EQ(colorOf(1), glm::vec3(1, 1, 0));  // the preset on the figure, which is selected
  EXPECT_EQ(colorOf(2), glm::vec3(0, 0, 1));  // the script's preset for the eyes
  EXPECT_EQ(colorOf(3), glm::vec3(0, 1, 0));  // the eyes' colour, over the script's
}

// The character above added alone, as the Library adds it: no scene file says what it wears, so it puts
// on the eyes its post-load script loads, in the script's preset, as DAZ Studio does
TEST(DazFigure, ACharacterAddedAlonePutsOnTheAddonsItsScriptLoads) {
  writeFigure();
  write("data/character.duf", R"({"scene": {
    "nodes": [{"id": "Figure", "url": "/data/figure.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/figure.dsf#body"}]}],
    "materials": [{"id": "Skin", "geometry": "#Figure-1", "groups": ["Skin"],
      "diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color", "value": [1, 0, 0]}}}],
    "extra": [{"type": "scene_post_load_script", "settings": {"PostLoadAddons": {"type": "settings", "value": {
      "Follower/Attachment/Head/Face/Eyes": {"type": "settings", "value": {"AssetName": "Eyes", "AssetFile": "/data/Eyes.duf",
        "Presets": {"type": "settings", "value": {"Mat": {"type": "settings", "value": {"PresetFile": "/data/eyes MAT.duf"}}}}}},
      "Follower/Attachment/Head/Face/Tears": {"type": "settings", "value": {"AssetName": "Tear", "AssetFile": "data/missing tear.duf"}}}}}}]}})");
  write("data/eyes.duf", R"({"scene": {
    "nodes": [{"id": "Eyes-7", "name": "Eyes", "url": "/data/figure.dsf#Figure", "geometries": [{"id": "Eyes-1", "url": "/data/figure.dsf#body"}]}]}})");
  write("data/eyes MAT.duf", R"({"scene": {"animations": [
    {"url": "Eyes#materials/Skin:?diffuse/value", "keys": [[0, [0, 0, 1]]]},
    {"url": "Eyes#materials/Nails:?diffuse/value", "keys": [[0, [0, 0, 1]]]}]}})");
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, {.asset = "data/character.duf"});
  ASSERT_TRUE(loaded) << loaded.error();
  // an add-on that isn't installed is a note, and the rest go on
  ASSERT_EQ(loaded->notes.size(), 1u);
  EXPECT_NE(loaded->notes[0].find("missing tear.duf"), std::string::npos) << loaded->notes[0];
  const fv::scene::Model& model = loaded->model;
  ASSERT_EQ(model.parts.size(), 4u);  // the figure's skin and nails, then the eyes'
  const auto colorOf = [&](size_t part) { return glm::vec3(model.materials[model.parts[part].material].baseColor); };
  EXPECT_EQ(colorOf(0), glm::vec3(1, 0, 0));  // the character's own
  EXPECT_EQ(colorOf(2), glm::vec3(0, 0, 1));  // the script's preset on the eyes it put on
  EXPECT_EQ(colorOf(3), glm::vec3(0, 0, 1));
}

// A character whose scene has its eyes already (a node of the add-on's name), and one a scene file says
// wears its eyes from another file: neither is given a second pair
TEST(DazFigure, AnAddonTheFigureHasAlreadyIsntPutOnAgain) {
  writeFigure();
  const std::string addons = R"("extra": [{"type": "scene_post_load_script", "settings": {"PostLoadAddons": {"type": "settings", "value": {
      "Follower/Attachment/Head/Face/Eyes": {"type": "settings", "value": {"AssetName": "Eyes", "AssetFile": "data/eyes.duf"}}}}}}])";
  write("data/own eyes.duf", R"({"scene": {"nodes": [
    {"id": "Figure", "url": "/data/figure.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/figure.dsf#body"}]},
    {"id": "Eyes", "name": "Eyes", "url": "/data/figure.dsf#Figure", "geometries": [{"id": "Eyes-1", "url": "/data/figure.dsf#body"}]}],
    )" + addons + "}}");
  write("data/character.duf", R"({"scene": {"nodes": [
    {"id": "Figure", "url": "/data/figure.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/figure.dsf#body"}]}],
    )" + addons + "}}");
  write("data/eyes.duf", R"({"scene": {
    "nodes": [{"id": "Eyes-7", "name": "Eyes", "url": "/data/figure.dsf#Figure", "geometries": [{"id": "Eyes-1", "url": "/data/figure.dsf#body"}]}]}})");
  write("data/hazel eyes.duf", R"({"scene": {
    "nodes": [{"id": "Eyes-9", "name": "Eyes", "url": "/data/figure.dsf#Figure", "geometries": [{"id": "Eyes-1", "url": "/data/figure.dsf#body"}]}]}})");
  AssetStore store(Library({library()}));
  for(const AssetRequest& request : {AssetRequest{.asset = "data/own eyes.duf"},
                                     AssetRequest{.asset = "data/character.duf", .worn = {{.asset = "data/hazel eyes.duf"}}},
                                     AssetRequest{.asset = "data/character.duf", .worn = {{.asset = "data/Eyes.duf"}}}}) {
    const auto loaded = loadAsset(store, request);
    ASSERT_TRUE(loaded) << loaded.error();
    EXPECT_EQ(loaded->model.parts.size(), 4u) << request.asset;  // the figure's two, and one pair of eyes'
  }
}

// A figure with an arm, its skin weighting the far quad to it, and a sleeve whose cuff hangs from the
// arm by a bone of the sleeve's own; the scene turns the arm a quarter about Z
TEST(DazFigure, AFiguresSkeletonPosesItAndWhatItWearsFollowsItsBones) {
  writeRigged();
  // the file turns the arm by an eighth; the scene's quarter goes over it
  write("data/rigged.duf", R"({"scene": {"nodes": [
    {"id": "Figure", "url": "/data/rigged.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/rigged.dsf#body"}]},
    {"id": "arm", "url": "/data/rigged.dsf#arm", "rotation": [{"id": "z", "current_value": 45}]}]}})");
  write("data/sleeve.dsf", R"({"geometry_library": [{"id": "cuff", "type": "polygon_mesh",
      "vertices": {"count": 3, "values": [[200, 0, 0], [210, 0, 0], [200, 10, 0]]},
      "polygon_material_groups": {"count": 1, "values": ["Cuff"]}, "polylist": {"count": 1, "values": [[0, 0, 0, 1, 2]]}}],
    "node_library": [{"id": "Sleeve", "type": "figure"},
      {"id": "arm", "type": "bone", "parent": "#Sleeve", "center_point": [{"id": "x", "value": 100}]},
      {"id": "cuffbone", "type": "bone", "parent": "#arm", "center_point": [{"id": "x", "value": 200}]}],
    "modifier_library": [{"id": "SkinBinding", "skin": {"geometry": "#cuff", "joints": [
      {"id": "cuffbone", "node": "#cuffbone", "node_weights": {"values": [[0, 1], [1, 1], [2, 1]]}}]}}]})");
  write("data/sleeve.duf", R"({"scene": {"nodes": [
    {"id": "Sleeve", "url": "/data/sleeve.dsf#Sleeve", "geometries": [{"id": "Sleeve-1", "url": "/data/sleeve.dsf#cuff"}]}]}})");
  AssetStore         store(Library({library()}));
  const AssetRequest request{.asset = "data/rigged.duf",
                             .worn  = {{.asset = "data/sleeve.duf"}},
                             .pose = {{.bone = "arm", .motion = fv::daz::Motion::Rotation, .axis = 2, .value = 90.0f}}};
  const auto         loaded = loadAsset(store, request);
  ASSERT_TRUE(loaded) << loaded.error();
  EXPECT_TRUE(loaded->notes.empty()) << loaded->notes[0];
  const fv::scene::Model& model = loaded->model;
  // the model's root, the figure and its arm, then the sleeve's own bone
  ASSERT_EQ(model.nodes.size(), 4u);
  EXPECT_EQ(model.nodes[3].name, "cuffbone");
  EXPECT_EQ(model.nodes[3].parent, 2u);
  ASSERT_EQ(loaded->pose.size(), model.nodes.size());

  fv::scene::RenderScene posed;
  fv::scene::flatten(model, loaded->pose, glm::mat4(1.0f), posed);
  ASSERT_EQ(posed.vertices.size(), 2u);
  const auto at = [&](size_t set, uint32_t position) {
    const auto& vertices = posed.vertices[set].positions;
    // the first vertex of that position: the unposed one has it at the file's place
    for(size_t v = 0; v < vertices.size(); ++v)
      if(glm::distance(model.vertices[set].vertices.positions[v], glm::vec3(position == 2 ? 2.0f :
                                                                            position == 1 ? 1.0f :
                                                                                            0.0f,
                                                                            0, 0))
         < 1e-5f)
        return vertices[v];
    return glm::vec3(-1.0f);
  };
  const auto near = [](const glm::vec3& a, const glm::vec3& b) { return glm::distance(a, b) < 1e-4f; };
  EXPECT_TRUE(near(at(0, 0), glm::vec3(0, 0, 0)));  // the figure's
  EXPECT_TRUE(near(at(0, 2), glm::vec3(1, 1, 0)));  // the arm's, turned about its joint
  // the elbow's half and half: halfway between staying and turning
  EXPECT_TRUE(near(at(0, 1), glm::vec3(1, 0, 0)));
  // the cuff follows the arm: its tip, 1.1 m out, now 1.1 m up from the joint
  const auto& cuff = posed.vertices[1].positions;
  ASSERT_EQ(cuff.size(), 3u);
  EXPECT_TRUE(near(cuff[1], glm::vec3(1, 1.1f, 0))) << cuff[1].x << " " << cuff[1].y;
}

// The rigged figure above as a character: its file dials a shape that lengthens the arm and moves its
// joint out with it; the scene dials an expression by its name and turns the arm about its new joint
TEST(DazFigure, ACharactersMorphsShapeItsMeshAndMoveItsJoints) {
  writeRigged();
  write("data/Morphs/Test/long.dsf", R"({"modifier_library": [
    {"id": "Long-0x1", "name": "Long", "parent": "#Figure", "channel": {"id": "value", "value": 0},
     "formulas": [{"output": "arm:#arm?center_point/x", "operations": [{"op": "push", "url": "Figure:#Long-0x1?value"}, {"op": "push", "val": 50}, {"op": "mult"}]}],
     "morph": {"vertex_count": 6, "deltas": {"values": [[2, 100, 0, 0], [5, 100, 0, 0]]}}},
    {"id": "Lift-0x2", "name": "Lift", "parent": "#Figure", "channel": {"id": "value", "value": 0},
     "morph": {"vertex_count": 6, "deltas": {"values": [[0, 0, 10, 0]]}}}]})");
  write("data/shaped.duf", R"({"scene": {"nodes": [
    {"id": "Figure", "url": "/data/rigged.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/rigged.dsf#body"}]}],
    "modifiers": [{"id": "Long", "url": "/data/Morphs/Test/long.dsf#Long-0x1", "channel": {"id": "value", "current_value": 1}},
                  {"id": "SkinBinding", "url": "/data/rigged.dsf#SkinBinding"}]}})");
  AssetStore         store(Library({library()}));
  const AssetRequest request{.asset = "data/shaped.duf",
                             .pose  = {{.bone = "arm", .motion = fv::daz::Motion::Rotation, .axis = 2, .value = 90.0f}},
                             .morphs = {{"Lift", 1.0f}, {"Frown", 1.0f}}};
  const auto         loaded = loadAsset(store, request);
  ASSERT_TRUE(loaded) << loaded.error();
  EXPECT_EQ(loaded->shapedBy, 2u);
  ASSERT_EQ(loaded->notes.size(), 1u);  // the expression it hasn't
  EXPECT_NE(loaded->notes[0].find("Frown"), std::string::npos) << loaded->notes[0];
  const fv::scene::Model& model = loaded->model;
  // its arm's joint half a metre further out, at rest where it stands
  EXPECT_NEAR(glm::distance(glm::vec3(model.nodes[2].local[3]), glm::vec3(1.5f, 0, 0)), 0.0f, 1e-5f);

  fv::scene::RenderScene posed;
  fv::scene::flatten(model, loaded->pose, glm::mat4(1.0f), posed);
  const auto& rest = model.vertices[0].vertices.positions;
  const auto& now  = posed.vertices[0].positions;
  const auto  near = [](const glm::vec3& a, const glm::vec3& b) { return glm::distance(a, b) < 1e-4f; };
  size_t      seen = 0;
  for(size_t v = 0; v < rest.size(); ++v) {
    // the far end, a metre longer, turned a quarter about the joint at 1.5 m
    if(near(rest[v], {3, 0, 0}) && ++seen)
      EXPECT_TRUE(near(now[v], {1.5f, 1.5f, 0})) << now[v].x << " " << now[v].y;
    // the near end, lifted by the scene's expression, held by the figure
    if(near(rest[v], {0, 0.1f, 0}) && ++seen)
      EXPECT_TRUE(near(now[v], {0, 0.1f, 0}));
  }
  EXPECT_EQ(seen, 2u);
}

// The rigged figure as a character whose shape lengthens its arm by a metre; it wears a shirt over its
// body, a centimetre off it, with a bone of the shirt's own at the arm's end, and eyes that have their
// own copy of the shape, which lifts one of their vertices
// A set: a box placed twice, once in a group moved a metre along x, raised half a metre and turned a
// quarter about y (about its own joint), and once at the root, twice its size; and the rigged figure
// twice, the second a metre and a half behind the first with its arm turned a quarter about z. Its
// nodes come in any order: a node is placed after its parent.
TEST(DazFigure, ASetsPropsAndFiguresStandWhereItsNodesPutThem) {
  writeRigged();
  write("data/box.dsf", R"({"geometry_library": [{"id": "box", "type": "polygon_mesh",
      "vertices": {"count": 3, "values": [[10, 0, 0], [20, 0, 0], [10, 10, 0]]},
      "polygon_material_groups": {"count": 1, "values": ["Wood"]}, "polylist": {"count": 1, "values": [[0, 0, 0, 1, 2]]}}],
    "node_library": [{"id": "Box", "type": "node", "center_point": [{"id": "x", "value": 10}, {"id": "y", "value": 0}, {"id": "z", "value": 0}]}]})");
  write("data/set.duf", R"({"node_library": [{"id": "Group", "type": "node"}],
    "scene": {"nodes": [
      {"id": "Box-1", "url": "/data/box.dsf#Box", "parent": "#Group-1", "translation": [{"id": "y", "current_value": 50}],
       "rotation": [{"id": "y", "current_value": 90}], "geometries": [{"id": "box-1", "url": "/data/box.dsf#box"}]},
      {"id": "Group-1", "url": "#Group", "translation": [{"id": "x", "current_value": 100}]},
      {"id": "Box-2", "url": "/data/box.dsf#Box", "general_scale": {"current_value": 2}, "geometries": [{"id": "box-2", "url": "/data/box.dsf#box"}]},
      {"id": "FigA", "url": "/data/rigged.dsf#Figure", "geometries": [{"id": "FigA-1", "url": "/data/rigged.dsf#body"}]},
      {"id": "armB", "url": "/data/rigged.dsf#arm", "parent": "#FigB", "rotation": [{"id": "z", "current_value": 90}]},
      {"id": "FigB", "url": "/data/rigged.dsf#Figure", "translation": [{"id": "z", "current_value": -150}],
       "geometries": [{"id": "FigB-1", "url": "/data/rigged.dsf#body"}]}]}})");
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, {.asset = "data/set.duf"});
  ASSERT_TRUE(loaded) << loaded.error();
  EXPECT_TRUE(loaded->notes.empty()) << loaded->notes[0];
  ASSERT_EQ(loaded->model.vertices.size(), 4u);
  fv::scene::RenderScene drawn;
  fv::scene::flatten(loaded->model, loaded->pose, glm::mat4(1.0f), drawn);
  // a vertex set's vertices where the scene places them
  const auto placed = [&](size_t set) {
    std::vector<glm::vec3> out;
    for(const auto& placement : drawn.placements)
      if(drawn.parts[placement.part].vertices == set)
        for(const glm::vec3& p : drawn.vertices[set].positions)
          out.push_back(glm::vec3(placement.toWorld * glm::vec4(p, 1.0f)));
    return out;
  };
  const auto has = [](const std::vector<glm::vec3>& points, const glm::vec3& p) {
    return std::ranges::any_of(points, [&](const glm::vec3& v) { return glm::distance(v, p) < 1e-5f; });
  };
  const auto inGroup = placed(0), atRoot = placed(1), first = placed(2), second = placed(3);
  EXPECT_TRUE(has(inGroup, {1.1f, 0.5f, 0}));
  EXPECT_TRUE(has(inGroup, {1.1f, 0.5f, -0.1f}));  // its far corner, turned from +x to -z
  EXPECT_TRUE(has(inGroup, {1.1f, 0.6f, 0}));
  EXPECT_TRUE(has(atRoot, {0.3f, 0, 0}));  // twice as far from its joint
  EXPECT_TRUE(has(atRoot, {0.1f, 0.2f, 0}));
  EXPECT_TRUE(has(first, {2, 0, 0}));       // the first figure's arm as it is
  EXPECT_TRUE(has(second, {1, 1, -1.5f}));  // the second's turned up about its own joint
  EXPECT_FALSE(has(second, {2, 0, -1.5f}));
}

// A SubD figure, a square, subdivided once; its character dials half of an HD morph that pulls a
// corner out, in the square's plane, and whose detail lifts the middle of an edge 4 cm off it
TEST(DazFigure, ASubdFigureIsDrawnRefinedWithItsHdDetail) {
  write("data/subd.dsf", R"({"geometry_library": [{"id": "body", "type": "subdivision_surface", "edge_interpolation_mode": "edges_only",
      "vertices": {"count": 4, "values": [[0, 0, 0], [100, 0, 0], [100, 100, 0], [0, 100, 0]]},
      "polygon_material_groups": {"count": 1, "values": ["Skin"]}, "polylist": {"count": 1, "values": [[0, 0, 0, 1, 2, 3]]}}],
    "node_library": [{"id": "Figure", "type": "figure"}]})");
  write("data/Morphs/Test/detail.dsf", R"({"modifier_library": [
    {"id": "Detail", "name": "Detail", "parent": "#Figure", "channel": {"id": "value", "value": 0},
     "morph": {"vertex_count": 4, "deltas": {"values": [[0, -10, -10, 0]]}, "hd_url": "/data/Morphs/Test/detail.dhdm"}}]})");
  // one level, one face, one edit: the face's child at corner 2, its corner 1 (the middle of the edge
  // from corner 1 to 2), 4 along the normal
  std::string dhdm, level;
  const auto  put = [](std::string& into, auto value) {
    into.append(reinterpret_cast<const char*>(&value), sizeof(value));
  };
  for(const uint32_t v : {0u, 1u})
    put(level, v);
  put(level, 0.0f);
  put(level, uint8_t((2 << 6) | (1 << 4)));
  put(level, uint8_t(0x20));
  put(level, 4.0f);
  put(level, 0.0f);
  for(const uint32_t v : {0xd0d0d0d0u, 1u, 0x3f800000u, 1u, 1u, 1u, 1u, uint32_t(level.size())})
    put(dhdm, v);
  write("data/Morphs/Test/detail.dhdm", dhdm + level);
  write("data/subd.duf", R"({"scene": {"nodes": [
    {"id": "Figure", "url": "/data/subd.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/subd.dsf#body"}]}],
    "modifiers": [{"id": "Detail", "url": "/data/Morphs/Test/detail.dsf#Detail", "channel": {"id": "value", "current_value": 0.5}}]}})");
  AssetStore store(Library({library()}));
  const auto cage = loadAsset(store, {.asset = "data/subd.duf"});
  const auto once = loadAsset(store, {.asset = "data/subd.duf"}, {.subdivision = 1});
  ASSERT_TRUE(cage) << cage.error();
  ASSERT_TRUE(once) << once.error();
  EXPECT_TRUE(once->notes.empty()) << once->notes[0];
  EXPECT_FALSE(cage->model.vertices[0].subdivision);
  EXPECT_EQ(cage->detailedBy, 0u);
  EXPECT_EQ(once->detailedBy, 1u);
  const fv::scene::ModelVertices& set = once->model.vertices[0];
  ASSERT_TRUE(set.subdivision);
  EXPECT_EQ(set.drawnCount(), 9u);
  EXPECT_EQ(once->model.parts[0].triangleCount(), 8u);
  // drawn: the corner's edge refined from the corner the morph pulled out, then the detail's half of 4 cm
  fv::scene::RenderScene drawn;
  fv::scene::flatten(once->model, once->pose, glm::mat4(1.0f), drawn);
  const auto has = [&](const glm::vec3& p) {
    return std::ranges::any_of(drawn.vertices[0].positions,
                               [&](const glm::vec3& v) { return glm::distance(v, p) < 1e-5f; });
  };
  EXPECT_TRUE(has({0.475f, -0.025f, 0}));  // a boundary edge's middle: sharp, halfway
  EXPECT_TRUE(has({1, 0.5f, 0.02f}));
}

TEST(DazFigure, WhatACharacterWearsIsFittedToHerShape) {
  writeRigged();
  write("data/Morphs/Test/long.dsf", R"({"modifier_library": [
    {"id": "Long-0x1", "name": "Long", "parent": "#Figure", "channel": {"id": "value", "value": 0},
     "formulas": [{"output": "arm:#arm?center_point/x", "operations": [{"op": "push", "url": "Figure:#Long-0x1?value"}, {"op": "push", "val": 50}, {"op": "mult"}]}],
     "morph": {"vertex_count": 6, "deltas": {"values": [[2, 100, 0, 0], [5, 100, 0, 0]]}}}]})");
  write("data/long.duf", R"({"scene": {"nodes": [
    {"id": "Figure", "url": "/data/rigged.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/rigged.dsf#body"}]}],
    "modifiers": [{"id": "Long", "url": "/data/Morphs/Test/long.dsf#Long-0x1", "channel": {"id": "value", "current_value": 1}}]}})");
  // over the arm's end, over the middle of the arm's quad, and over the joint
  write("data/shirt/shirt.dsf", R"({"geometry_library": [{"id": "shirt", "type": "polygon_mesh",
      "vertices": {"count": 3, "values": [[200, 1, 0], [150, 1, 50], [100, 1, 50]]},
      "polygon_material_groups": {"count": 1, "values": ["Cloth"]}, "polylist": {"count": 1, "values": [[0, 0, 0, 1, 2]]}}],
    "node_library": [{"id": "Shirt", "type": "figure"},
      {"id": "arm", "type": "bone", "parent": "#Shirt", "center_point": [{"id": "x", "value": 100}]},
      {"id": "tail", "type": "bone", "parent": "#arm", "center_point": [{"id": "x", "value": 200}]}],
    "modifier_library": [{"id": "SkinBinding", "skin": {"geometry": "#shirt", "joints": [
      {"id": "tail", "node": "#tail", "node_weights": {"values": [[0, 1], [1, 1], [2, 1]]}}]}}]})");
  write("data/shirt.duf", R"({"scene": {"nodes": [
    {"id": "Shirt", "url": "/data/shirt/shirt.dsf#Shirt", "geometries": [{"id": "Shirt-1", "url": "/data/shirt/shirt.dsf#shirt"}]}]}})");
  write("data/eyes/eyes.dsf", R"({"geometry_library": [{"id": "eyes", "type": "polygon_mesh",
      "vertices": {"count": 3, "values": [[0, 1, 0], [10, 1, 0], [0, 1, 10]]},
      "polygon_material_groups": {"count": 1, "values": ["Eye"]}, "polylist": {"count": 1, "values": [[0, 0, 0, 1, 2]]}}],
    "node_library": [{"id": "Eyes", "type": "figure"}]})");
  write("data/eyes/Morphs/Test/Long.dsf", R"({"modifier_library": [
    {"id": "Long-0x9", "name": "Long", "parent": "#Eyes", "channel": {"id": "value", "value": 0},
     "morph": {"vertex_count": 3, "deltas": {"values": [[0, 0, 0, 7]]}}}]})");
  write("data/eyes.duf", R"({"scene": {"nodes": [
    {"id": "Eyes", "url": "/data/eyes/eyes.dsf#Eyes", "geometries": [{"id": "Eyes-1", "url": "/data/eyes/eyes.dsf#eyes"}]}]}})");
  AssetStore store(Library({library()}));
  const AssetRequest request{.asset = "data/long.duf", .worn = {{.asset = "data/shirt.duf"}, {.asset = "data/eyes.duf"}}};
  const auto loaded = loadAsset(store, request);
  ASSERT_TRUE(loaded) << loaded.error();
  EXPECT_TRUE(loaded->notes.empty()) << loaded->notes[0];
  EXPECT_EQ(loaded->fitted, 2u);
  EXPECT_EQ(loaded->shapedBy, 2u);  // the body's shape, and the eyes' copy
  const fv::scene::Model& model = loaded->model;
  ASSERT_EQ(model.vertices.size(), 3u);

  // the shirt as the body under it moves: the end a metre out, the quad's middle half that, the
  // joint not at all; and the shirt's own bone out with the end of the arm
  const auto near = [](const glm::vec3& a, const glm::vec3& b) { return glm::distance(a, b) < 1e-4f; };
  const auto has  = [&](size_t set, const glm::vec3& p) {
    return std::ranges::any_of(model.vertices[set].vertices.positions, [&](const glm::vec3& v) { return near(v, p); });
  };
  EXPECT_TRUE(has(1, {3, 0.01f, 0}));
  EXPECT_TRUE(has(1, {2, 0.01f, 0.5f}));
  EXPECT_TRUE(has(1, {1, 0.01f, 0.5f}));
  // the eyes by their own copy, which the body's quad under them doesn't move
  EXPECT_TRUE(has(2, {0, 0.01f, 0.07f}));
  EXPECT_TRUE(has(2, {0.1f, 0.01f, 0}));
  ASSERT_EQ(model.nodes.size(), 4u);
  EXPECT_EQ(model.nodes[3].name, "tail");
  EXPECT_TRUE(near(glm::vec3(model.nodes[1].local[3] + model.nodes[2].local[3] + model.nodes[3].local[3]), {3, 0, 0}));

  // at rest, each skin holds its mesh where it was fitted
  fv::scene::RenderScene rest;
  fv::scene::flatten(model, loaded->pose, glm::mat4(1.0f), rest);
  for(size_t set = 0; set < model.vertices.size(); ++set)
    for(size_t v = 0; v < model.vertices[set].vertices.positions.size(); ++v)
      EXPECT_TRUE(near(rest.vertices[set].positions[v], model.vertices[set].vertices.positions[v])) << set << " " << v;

  // with a cache folder: bound and kept there the first run, and fitted alike from it the next; a
  // damaged cache file is bound again
  const std::filesystem::path cache = library() / "fit_cache";
  std::filesystem::remove_all(cache);
  const auto fittedWith = [&] {
    AssetStore cached(Library({library()}), cache);
    const auto again = loadAsset(cached, request);
    EXPECT_TRUE(again) << again.error();
    return again ? again->model.vertices : fv::scene::SharedItems<fv::scene::ModelVertices>();
  };
  const auto sameAsFirst = [&](const fv::scene::SharedItems<fv::scene::ModelVertices>& sets) {
    ASSERT_EQ(sets.size(), model.vertices.size());
    for(size_t set = 0; set < sets.size(); ++set)
      EXPECT_EQ(sets[set].vertices.positions, model.vertices[set].vertices.positions) << set;
  };
  sameAsFirst(fittedWith());
  std::vector<std::filesystem::path> fits;
  for(const auto& entry : std::filesystem::directory_iterator(cache))
    if(entry.path().filename().string().starts_with("fit-"))
      fits.push_back(entry.path());
  ASSERT_EQ(fits.size(), 2u);  // the shirt's and the eyes'
  sameAsFirst(fittedWith());
  std::filesystem::resize_file(fits[0], std::filesystem::file_size(fits[0]) - 1);
  sameAsFirst(fittedWith());
}

// With FV_DAZ_LIBRARY naming a content folder: a Genesis 9 character and what she wears, as a scene
// file has them, and how long they take
TEST(DazFigure, ACharacterAndHerWornItemsLoadFromARealLibrary) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  AssetStore         store(Library({*root}));
  const AssetRequest request{
      .asset = "People/Genesis 9/Characters/Leyla 9.duf",
      .worn  = {{.asset = "data/Daz 3D/Genesis 9/Genesis 9 Eyelashes/Tools/Script Loads/Genesis 9 Eyelashes.duf"},
                {.asset = "data/Daz 3D/Genesis 9/Genesis 9 Eyes/Tools/Script Loads/Genesis 9 Eyes.duf"},
                {.asset = "data/Daz 3D/Genesis 9/Genesis 9 Mouth/Tools/Script Loads/Genesis 9 Mouth.duf"}}};
  const auto   started = std::chrono::steady_clock::now();
  const auto   loaded  = loadAsset(store, request);
  const double ms      = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  ASSERT_TRUE(loaded) << loaded.error();
  size_t triangles = 0;
  for(const auto& part : loaded->model.parts)
    triangles += part.triangleCount();
  std::printf("Leyla 9 and %zu worn items: %zu parts, %zu triangles, %zu materials, %zu images in %.0f ms\n",
              request.worn.size(), loaded->model.parts.size(), triangles, loaded->model.materials.size(),
              loaded->model.images.size(), ms);
  for(const std::string& note : loaded->notes)
    std::printf("  note: %s\n", note.c_str());
  EXPECT_GT(triangles, 40000u);
  // the eyes as the character's script dresses them: the moisture over them clear, the eyes' map read
  size_t eyes = 0;
  for(const fv::scene::Material& material : loaded->model.materials) {
    if(material.name.starts_with("EyeMoisture"))
      EXPECT_TRUE(material.film) << material.name;
    if(material.name == "Eye Left" || material.name == "Eye Right") {
      ++eyes;
      EXPECT_TRUE(material.baseColorTexture.image) << material.name;
    }
  }
  EXPECT_EQ(eyes, 2u);

  // shaped by her character's morphs: what she wears fitted to her shape, and her skeleton, at rest,
  // putting every vertex back where her shape has it
  const fv::scene::Model& model = loaded->model;
  std::printf("  shaped by %zu morphs\n", loaded->shapedBy);
  EXPECT_GE(loaded->shapedBy, 2u);  // her head and her body
  // what the request says she wears, and the tear and the brows her script puts on as well
  EXPECT_EQ(loaded->fitted, request.worn.size() + 2);
  std::printf("  %zu nodes, %zu skins, the most influence sets %zu\n", model.nodes.size(), model.skins.size(),
              std::ranges::max(model.vertices, {}, [](const auto& set) { return set.influences.size(); }).influences.size());
  EXPECT_GT(model.nodes.size(), 100u);
  EXPECT_EQ(model.skins.size(), model.vertices.size());
  fv::scene::RenderScene rest;
  fv::scene::flatten(model, loaded->pose, glm::mat4(1.0f), rest);
  std::vector<float> worst(model.vertices.size(), 0.0f);
  for(size_t set = 0; set < model.vertices.size(); ++set)
    for(size_t v = 0; v < model.vertices[set].vertices.positions.size(); ++v)
      worst[set] =
          std::max(worst[set], glm::distance(model.vertices[set].vertices.positions[v], rest.vertices[set].positions[v]));
  for(size_t set = 0; set < worst.size(); ++set)
    EXPECT_LT(worst[set], 1e-4f) << set;

  // her eyeballs fitted where her shape's formulas put her eyes' joints: within a millimetre or two of
  // where Genesis 9's own are from theirs (her sockets aren't its)
  AssetRequest unshaped = request;
  unshaped.asset        = "People/Genesis 9/Genesis 9.duf";
  const auto base       = loadAsset(store, unshaped);
  ASSERT_TRUE(base) << base.error();
  const auto fitted = eyesOffJoints(model), baseEyes = eyesOffJoints(base->model);
  for(size_t e = 0; e < fitted.size(); ++e) {
    const glm::vec3 off = (fitted[e] - baseEyes[e]) * 1000.0f;
    std::printf("  eye %zu: %.2f %.2f %.2f mm off where Genesis 9's is\n", e, off.x, off.y, off.z);
    EXPECT_LT(glm::length(off), 2.0f) << e;
  }

  // her joints near where her file's previews have them: they were saved against an older Genesis 9,
  // whose feet stood 1.2 cm lower (Deva 9's are off by the same; IST Esme's, below, aren't)
  const auto [compared, furthest] = furthestFromPreview(store, request.asset, model);
  std::printf("  %zu joints as her file has them, the furthest %.2f mm off\n", compared, furthest * 1000.0f);
  EXPECT_GT(compared, 100u);
  EXPECT_LT(furthest, 0.015f);

  // the folder's index is kept: a second figure loads without reading it again
  const auto   again   = std::chrono::steady_clock::now();
  const auto   second  = loadAsset(store, request);
  const double againMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - again).count();
  ASSERT_TRUE(second) << second.error();
  std::printf("  again in %.0f ms\n", againMs);

  // her left elbow bent right in: its joint corrective comes in with it
  AssetRequest bent = request;
  bent.pose         = {{.bone = "l_forearm", .motion = fv::daz::Motion::Rotation, .axis = 1, .value = -135.0f}};
  const auto elbow  = loadAsset(store, bent);
  ASSERT_TRUE(elbow) << elbow.error();
  std::printf("  her elbow bent: shaped by %zu morphs\n", elbow->shapedBy);
  EXPECT_GT(elbow->shapedBy, loaded->shapedBy);
}

// With FV_DAZ_LIBRARY naming a content folder: a Genesis 9 character added alone, as the Library adds
// her, wears what her script puts on: her eyes, mouth, lashes, tear and brows, the eyes in her colours
TEST(DazFigure, ARealCharacterAddedAloneWearsHerEyesMouthLashesTearAndBrows) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  AssetStore store(Library({*root}));
  const auto loaded = loadAsset(store, {.asset = "People/Genesis 9/Characters/Leyla 9.duf"});
  ASSERT_TRUE(loaded) << loaded.error();
  ASSERT_TRUE(loaded->figure);
  std::vector<std::string> nodes;
  for(const fv::daz::EditableFigure::Item& item : loaded->figure->items())
    nodes.push_back(item.node);
  for(const std::string_view node : {"Genesis9Eyes", "Genesis9Mouth", "Genesis9Eyelashes", "Genesis9Tear", "G9EyebrowCards"})
    EXPECT_EQ(std::ranges::count(nodes, node), 1) << node;
  size_t eyes = 0;
  for(const fv::scene::Material& material : loaded->model.materials)
    if(material.name == "Eye Left" || material.name == "Eye Right") {
      ++eyes;
      EXPECT_TRUE(material.baseColorTexture.image) << material.name;
    }
  EXPECT_EQ(eyes, 2u);
}

// With FV_DAZ_LIBRARY naming a content folder: an outfit on a character whose shape isn't Genesis 9's
// (Leyla 9 is shorter and slighter) is as far off her body, vertex by vertex, as it is off Genesis 9's
TEST(DazFigure, HerClothesSitOnHerAsTheySitOnGenesis9) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  AssetStore store(Library({*root}));
  const AssetRequest leyla{.asset = "People/Genesis 9/Characters/Leyla 9.duf",
                           .worn = {{.asset = "People/Genesis 9/Clothing/tentman/Night City Outfit/Night City Outfit !Outfit.duf"}}};
  AssetRequest genesis9 = leyla;
  genesis9.asset        = "People/Genesis 9/Genesis 9.duf";
  const auto   started  = std::chrono::steady_clock::now();
  const auto   fitted   = loadAsset(store, leyla);
  const double ms       = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  const auto   base     = loadAsset(store, genesis9);
  ASSERT_TRUE(fitted) << fitted.error();
  ASSERT_TRUE(base) << base.error();
  ASSERT_EQ(fitted->fitted, 7u);  // the bodysuit and the boots, and her script's eyes, mouth, lashes, tear and brows
  // each of the outfit's vertices' distance from the body it's on (not her script's add-ons': Leyla's
  // has brows that Genesis 9's hasn't)
  const auto offBody = [&](const fv::daz::LoadedAsset& loaded) {
    const fv::scene::Model& model = loaded.model;
    std::vector<glm::uvec3> triangles;
    for(const auto& part : model.parts)
      if(part.vertices == 0)
        for(size_t i = 0; i + 2 < part.indices.size(); i += 3)
          triangles.emplace_back(part.indices[i], part.indices[i + 1], part.indices[i + 2]);
    const auto&                 body = model.vertices[0].vertices.positions;
    const fv::daz::SurfaceIndex surface(body, triangles);
    std::vector<uint32_t>       outfit;
    for(const fv::daz::EditableFigure::Item& item : loaded.figure->items())
      if(item.asset == leyla.worn[0].asset)
        outfit.insert(outfit.end(), item.sets.begin(), item.sets.end());
    std::vector<float> out;
    for(const uint32_t set : outfit) {
      const auto& worn  = model.vertices[set].vertices.positions;
      const auto  bound = fv::daz::bindToSurface(surface, worn, {});
      for(size_t v = 0; v < worn.size(); ++v)
        out.push_back(glm::distance(worn[v], bound[v].weights.x * body[bound[v].corners.x]
                                                 + bound[v].weights.y * body[bound[v].corners.y]
                                                 + bound[v].weights.z * body[bound[v].corners.z]));
    }
    return out;
  };
  const std::vector<float> on = offBody(*fitted), onBase = offBody(*base);
  ASSERT_FALSE(on.empty());
  ASSERT_EQ(on.size(), onBase.size());
  std::vector<float> change(on.size());
  for(size_t v = 0; v < on.size(); ++v)
    change[v] = std::abs(on[v] - onBase[v]);
  std::ranges::sort(change);
  const auto share = [&](double fraction) { return change[size_t(double(change.size() - 1) * fraction)] * 1000.0f; };
  std::printf(
      "Leyla 9 in the Night City Outfit in %.0f ms: %zu vertices as far off her as off Genesis 9 within %.2f mm (half), "
      "%.2f mm (95%%), %.2f mm (99%%), the most %.1f mm\n",
      ms, change.size(), share(0.5), share(0.95), share(0.99), change.back() * 1000.0f);
  EXPECT_LT(share(0.95), 2.0f);
}

// A strand hair: two strands of three points a metre and a half up, which DAZ grows two more hairs
// about each before it renders, within a centimetre of them; simulated, so they settle by their
// surface's dForce settings
TEST(DazFigure, AStrandHairIsDrawnAsRibbonsWithTheHairsDazGrowsAboutItsGuides) {
  write("data/hair.dsf", R"({"geometry_library": [{"id": "hair", "type": "polygon_mesh",
      "vertices": {"count": 6, "values": [[0, 170, 0], [0, 160, 0], [0, 150, 0], [10, 170, 0], [10, 160, 0], [10, 150, 0]]},
      "polygon_material_groups": {"count": 1, "values": ["Strands"]},
      "polygon_groups": {"count": 1, "values": ["head"]},
      "polyline_list": {"count": 3, "values": [[0, 0, 0, 1, 2], [0, 0, 3, 4, 5], [0, 0, 9]]}}],
    "node_library": [{"id": "Hair", "type": "node"}]})");
  write("data/hair.duf", R"({"modifier_library": [
      {"id": "SPS", "extra": [{"type": "studio/simulation_settings/dynamic_simulation"}, {"type": "studio_modifier_channels", "channels": [
        {"channel": {"id": "PreRender Hairs Per Guide", "value": 2}}, {"channel": {"id": "PreRender Hair Distribution Radius", "value": 1}},
        {"channel": {"id": "PreRender Hair Seed", "value": 7}}, {"channel": {"id": "Local Shape Constraint Stiffness", "value": 0.8}},
        {"channel": {"id": "Collision Offset", "value": 0.3}}, {"channel": {"id": "Damping", "value": 0.1}}]}]},
      {"id": "Simulation", "extra": [{"type": "studio/modifier/dynamic_simulation"}]},
      {"id": "Generator", "extra": [{"type": "studio/modifier/dynamic_generate_hair", "generates_for_render": true},
        {"type": "studio_modifier_channels", "channels": [{"channel": {"id": "Generate PreRender Hairs", "value": true}}]}]}],
    "scene": {
      "nodes": [{"id": "Hair", "url": "/data/hair.dsf#Hair", "geometries": [{"id": "geometry", "url": "/data/hair.dsf#hair"}]}],
      "modifiers": [{"id": "SPS-1", "url": "#SPS", "parent": "#geometry", "groups": ["Strands"],
                     "extra": [{"type": "studio/simulation_settings/dynamic_simulation"}]},
                    {"id": "Generator-1", "url": "#Generator", "parent": "#Hair", "extra": [{"type": "studio/modifier/dynamic_generate_hair"}]},
                    {"id": "Simulation-1", "url": "#Simulation", "parent": "#Hair", "extra": [{"type": "studio/modifier/dynamic_simulation"}]}],
      "materials": [{"id": "Strands", "geometry": "#geometry", "groups": ["Strands"], "extra": [{"type": "studio_material_channels", "channels": [
        {"channel": {"id": "Line Start Width", "value": 0.2}}, {"channel": {"id": "Line End Width", "value": 0.1}},
        {"channel": {"id": "Hair Root Color", "value": [0.5, 0.25, 0]}}, {"channel": {"id": "Hair Tip Color", "value": [0.5, 0.25, 0]}}]}]}]}})");
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, {.asset = "data/hair.duf"});
  ASSERT_TRUE(loaded) << loaded.error();
  const fv::scene::Model& model = loaded->model;
  ASSERT_EQ(model.vertices.size(), 1u);
  ASSERT_TRUE(model.vertices[0].strands);
  const fv::scene::Strands& strands = *model.vertices[0].strands;
  // the two guides (the strand of one point left out), then two hairs about each
  ASSERT_EQ(strands.strandCount(), 6u);
  ASSERT_EQ(strands.shift.size(), strands.points.size());
  for(size_t c = 0; c < strands.points.size(); ++c) {
    if(c < 6)
      EXPECT_EQ(strands.shift[c], glm::vec2(0.0f));
    else {
      EXPECT_LE(glm::length(strands.shift[c]), 0.01f + 1e-6f);
      EXPECT_GE(strands.shift[c].y, 0.0f);  // out from the head, not into it
    }
  }
  EXPECT_EQ(strands.points[6], strands.points[0]);  // the first guide's first hair runs through its points
  // every strand settles by its group's settings: what they set, DAZ's defaults for the rest
  ASSERT_EQ(strands.dynamics.size(), 1u);
  EXPECT_EQ(strands.dynamicsOf, std::vector<uint32_t>(6, 0u));
  EXPECT_FLOAT_EQ(strands.dynamics[0].shapeRoot, 0.8f);
  EXPECT_FLOAT_EQ(strands.dynamics[0].offset, 0.003f);
  EXPECT_FLOAT_EQ(strands.dynamics[0].damping, 0.1f);
  EXPECT_FLOAT_EQ(strands.dynamics[0].shapeTip, fv::scene::Strands::Dynamics{}.shapeTip);
  EXPECT_TRUE(strands.dynamics[0].collides);
  // 0.2 mm at the root (a round strand's as a flat ribbon), half that at the tip
  const float root = 0.0002f * std::numbers::pi_v<float> / 2.0f;
  EXPECT_NEAR(strands.halfWidth[2] * 2.0f, root / 2.0f, 1e-7f);
  // its ribbons, coloured root to tip: two segments a strand, each in two pieces of two triangles
  ASSERT_EQ(model.parts.size(), 1u);
  EXPECT_EQ(model.parts[0].triangleCount(), 6u * 2u * 2u * 2u);
  EXPECT_TRUE(model.materials[model.parts[0].material].baseColorTexture.image);
  // strand by strand in the order of their level of detail, so a share of the hair is the head of its
  // triangles (the renderer's live hair)
  EXPECT_TRUE(strands.lodOrdered);
  std::vector<size_t> order = {0, 1, 2, 3, 4, 5};
  fv::scene::sortByLod(order);
  std::vector<uint32_t> inOrder;
  for(const size_t l : order)
    strands.appendTriangles(l, inOrder);
  EXPECT_EQ(model.parts[0].indices.items(), inOrder);
  fv::scene::RenderScene drawn;
  fv::scene::flatten(model, loaded->pose, glm::mat4(1.0f), drawn);
  EXPECT_EQ(drawn.vertices[0].positions.size(), strands.drawnCount());
  EXPECT_TRUE(drawn.firstProblem().empty()) << drawn.firstProblem();
}

// With FV_DAZ_LIBRARY naming a content folder: a strand hair she wears is drawn as ribbons hanging
// from her head, a fraction of a millimetre wide, coloured root to tip
TEST(DazFigure, HerStrandHairIsDrawnAsRibbonsFromHerHead) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  AssetStore         store(Library({*root}));
  const AssetRequest request{
      .asset = "People/Genesis 9/Characters/Leyla 9.duf",
      .worn = {{.asset = "People/Genesis 9/Hair/Daz Originals/Lena Festival Long Curls Hair/Lena Festival Curls and Braid.duf"}}};
  const auto   started = std::chrono::steady_clock::now();
  const auto   loaded  = loadAsset(store, request);
  const double loadMs  = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  ASSERT_TRUE(loaded) << loaded.error();
  for(const std::string& note : loaded->notes)
    std::printf("  note: %s\n", note.c_str());
  const fv::scene::Model& model   = loaded->model;
  size_t                  strands = 0, points = 0;
  std::vector<float>      widths;
  for(const auto& set : model.vertices)
    if(set.strands) {
      EXPECT_TRUE(set.strands->lodOrdered);
      strands += set.strands->strandCount();
      points += set.strands->points.size();
      for(size_t c = 0; c < set.strands->points.size(); c += 97)  // a sample of them
        if(set.strands->along[c] > 0.5f)
          widths.push_back(set.strands->halfWidth[c] * 2.0f);
    }
  ASSERT_GT(strands, 10000u);
  std::ranges::sort(widths);
  const float width = widths.empty() ? 0.0f : widths[widths.size() / 2];

  const auto             posing = std::chrono::steady_clock::now();
  fv::scene::RenderScene drawn;
  fv::scene::flatten(model, loaded->pose, glm::mat4(1.0f), drawn);
  const double poseMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - posing).count();
  // the hair's ribbons and their bounds, and the figure's
  fv::scene::Bounds hair, figure;
  size_t            ribbonTriangles = 0, coloured = 0;
  bool              finite = true;
  for(size_t s = 0; s < model.vertices.size(); ++s)
    for(const glm::vec3& p : drawn.vertices[s].positions) {
      (model.vertices[s].strands ? hair : figure).add(p);
      finite = finite && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
    }
  // its hair's colours run root to tip (its elastic band's, a plain diffuse, doesn't)
  for(const auto& part : model.parts)
    if(model.vertices[part.vertices].strands) {
      ribbonTriangles += part.triangleCount();
      coloured += model.materials[part.material].baseColorTexture.image ? 1 : 0;
    }
  EXPECT_GE(coloured, 5u);
  std::printf(
      "Leyla 9's hair: %zu strands of %zu points, %zu ribbon triangles, %.2f mm wide past halfway; loaded in %.0f ms, "
      "posed in %.0f ms; hair from %.2f to %.2f m high, her %.2f to %.2f\n",
      strands, points, ribbonTriangles, width * 1000.0f, loadMs, poseMs, hair.min.y, hair.max.y, figure.min.y,
      figure.max.y);
  EXPECT_TRUE(finite);
  // from the top of her head (within a few centimetres of it) down past her shoulders
  EXPECT_NEAR(hair.max.y, figure.max.y, 0.05f);
  EXPECT_LT(hair.min.y, figure.max.y - 0.3f);
  EXPECT_GT(width, 0.00002f);
  EXPECT_LT(width, 0.002f);
}

// With FV_DAZ_LIBRARY naming a content folder: a character subdivided twice, as the app's scenes ask,
// with her HD morphs' detail, and how long that takes to load and to pose. The detail lands where its
// faces and corners name: neighbouring vertices move alike (a misplaced edit moves a vertex alone).
TEST(DazFigure, ACharacterIsDrawnSubdividedWithHerHdDetail) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  AssetStore store(Library({*root}));
  const AssetRequest esme{.asset = "People/Genesis 9/Characters/IST Esme for G9.duf",
                          .worn = {{.asset = "data/Daz 3D/Genesis 9/Genesis 9 Eyes/Tools/Script Loads/Genesis 9 Eyes.duf"},
                                   {.asset = "data/Daz 3D/Genesis 9/Genesis 9 Mouth/Tools/Script Loads/Genesis 9 Mouth.duf"}}};
  const auto   started = std::chrono::steady_clock::now();
  const auto   loaded  = loadAsset(store, esme, {.subdivision = 2});
  const double loadMs  = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  ASSERT_TRUE(loaded) << loaded.error();
  for(const std::string& note : loaded->notes)
    std::printf("  note: %s\n", note.c_str());
  const fv::scene::Model& model = loaded->model;
  fv::scene::RenderScene  drawn;
  const auto              posing = std::chrono::steady_clock::now();
  fv::scene::flatten(model, loaded->pose, glm::mat4(1.0f), drawn);
  const double poseMs    = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - posing).count();
  size_t       triangles = 0;
  for(const auto& part : drawn.parts)
    triangles += part.triangleCount();
  std::printf("IST Esme subdivided twice: %zu triangles, %zu HD morphs, loaded in %.0f ms, posed in %.0f ms\n",
              triangles, loaded->detailedBy, loadMs, poseMs);
  EXPECT_GT(triangles, 800000u);
  EXPECT_GE(loaded->detailedBy, 2u);  // her navel's and her mouth's

  // her body's detail: each finest vertex's move, and how alike the moves at either end of each edge are
  const fv::scene::ModelVertices& body = model.vertices[0];
  ASSERT_TRUE(body.subdivision);
  ASSERT_TRUE(body.detail);
  const auto             with    = fv::scene::refine(*body.subdivision, body.vertices.positions, body.detail.get()),
                         without = fv::scene::refine(*body.subdivision, body.vertices.positions);
  std::vector<glm::vec3> move(body.subdivision->finestCount(), glm::vec3(0.0f));
  for(size_t i = 0; i < body.subdivision->vertexOf.size(); ++i)
    move[body.subdivision->vertexOf[i]] = with.positions[i] - without.positions[i];
  double alike = 0.0, most = 0.0;
  size_t edges = 0;
  for(const glm::uvec4& quad : body.subdivision->quads)
    for(glm::length_t c = 0; c < 4; ++c) {
      const glm::vec3 a = move[quad[c]], b = move[quad[(c + 1) % 4]];
      most = std::max(most, double(glm::length(a)));
      if(glm::length(a) > 1e-5f && glm::length(b) > 1e-5f) {
        alike += glm::dot(glm::normalize(a), glm::normalize(b));
        ++edges;
      }
    }
  ASSERT_GT(edges, 0u);
  std::printf("  her body's detail: %zu edges moved, alike by %.2f on average, the most %.2f mm\n", edges,
              alike / double(edges), most * 1000.0);
  EXPECT_GT(alike / double(edges), 0.5);
}

// With FV_DAZ_LIBRARY naming a content folder: a set, a night club (a building rigged as a figure,
// its walls bones, and 150 props on them: candles, lamps, chairs), loads with each prop inside the
// building, where its nodes put it
TEST(DazFigure, ASetsPropsStandInsideItsBuilding) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  AssetStore   store(Library({*root}));
  const auto   started = std::chrono::steady_clock::now();
  const auto   loaded  = loadAsset(store, {.asset = "Environments/STZ_Night_club_2/STZ_Night_club_2(Full_Scene).duf"});
  const double ms      = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  ASSERT_TRUE(loaded) << loaded.error();
  for(const std::string& note : loaded->notes)
    std::printf("  note: %s\n", note.c_str());
  fv::scene::RenderScene drawn;
  fv::scene::flatten(loaded->model, loaded->pose, glm::mat4(1.0f), drawn);
  // the building's box (its set is the first), and each other placement's middle
  fv::scene::Bounds building;
  for(const glm::vec3& p : drawn.vertices[0].positions)
    building.add(p);
  size_t inside = 0, placed = 0;
  for(const auto& placement : drawn.placements) {
    const uint32_t set = drawn.parts[placement.part].vertices;
    if(set == 0)
      continue;
    fv::scene::Bounds box;
    for(const glm::vec3& p : drawn.vertices[set].positions)
      box.add(glm::vec3(placement.toWorld * glm::vec4(p, 1.0f)));
    const glm::vec3 middle = (box.min + box.max) * 0.5f;
    ++placed;
    if(glm::all(glm::greaterThanEqual(middle, building.min)) && glm::all(glm::lessThanEqual(middle, building.max)))
      ++inside;
  }
  std::printf("the night club: %zu nodes, %zu of %zu placed parts inside its building, in %.0f ms\n",
              loaded->model.nodes.size(), inside, placed, ms);
  EXPECT_GT(placed, 100u);
  EXPECT_EQ(inside, placed);
  // its nine spotlights, inside it too, and its candles' and lamps' glow
  const size_t emitting = std::ranges::count_if(loaded->model.materials, [](const auto& m) { return m.emits(); });
  std::printf("  %zu lights, %zu of %zu materials giving off light\n", drawn.lights.size(), emitting,
              loaded->model.materials.size());
  for(const auto& light : drawn.lights)
    std::printf("  light: type %d, intensity %.4g, at (%.2f, %.2f, %.2f) down (%.2f, %.2f, %.2f)\n",
                int(light.light.type), light.light.intensity, light.position.x, light.position.y, light.position.z,
                light.direction.x, light.direction.y, light.direction.z);
  EXPECT_EQ(drawn.lights.size(), 9u);
  for(const auto& light : drawn.lights)
    EXPECT_TRUE(glm::all(glm::greaterThanEqual(light.position, building.min))
                && glm::all(glm::lessThanEqual(light.position, building.max)));
  EXPECT_GT(emitting, 10u);
}

// With FV_DAZ_LIBRARY naming a content folder: a character subdivided, exported as a GLB and read back,
// is drawn where she was (each material's corners alike), and her skin still poses her
TEST(DazFigure, AnExportedCharacterOpensAsDrawnAndKeepsHerRig) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  AssetStore store(Library({*root}));
  const AssetRequest esme{.asset = "People/Genesis 9/Characters/IST Esme for G9.duf",
                          .worn = {{.asset = "data/Daz 3D/Genesis 9/Genesis 9 Eyes/Tools/Script Loads/Genesis 9 Eyes.duf"}}};
  const auto loaded = loadAsset(store, esme, {.maxTextureSize = 64, .subdivision = 1});
  ASSERT_TRUE(loaded) << loaded.error();
  const auto               model = std::make_shared<const fv::scene::Model>(loaded->model);
  const fv::io::ExportProp prop{.name = "Esme", .model = model, .pose = loaded->pose};
  const auto               folder = std::filesystem::path(testing::TempDir()) / "fv_daz_export";
  std::filesystem::create_directories(folder);
  const auto   started  = std::chrono::steady_clock::now();
  const auto   written  = fv::io::exportGlb(std::span(&prop, 1), folder / "esme.glb");
  const double exportMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  ASSERT_TRUE(written.ok()) << written.error;
  const auto read = fv::io::importGltf(folder / "esme.glb");
  ASSERT_TRUE(read.ok()) << read.error;
  std::printf("Esme exported: %llu triangles, %zu images, %zu joints, %.1f MB in %.0f ms\n",
              static_cast<unsigned long long>(written.stats.triangles), written.stats.images, written.stats.joints,
              double(written.bytes) / 1e6, exportMs);
  for(const std::string& note : written.notes)
    std::printf("  note: %s\n", note.c_str());

  // each material's corners, counted and boxed, before and after: one prop, so its materials keep their order
  struct Corners {
    size_t            count = 0;
    fv::scene::Bounds box;
  };
  const auto cornersOf = [](const fv::scene::RenderScene& scene) {
    std::vector<Corners> out(scene.materials.size());
    for(const auto& placement : scene.placements) {
      const auto& part = scene.parts[placement.part];
      for(const uint32_t i : part.indices) {
        out[part.material].count++;
        out[part.material].box.add(glm::vec3(placement.toWorld * glm::vec4(scene.vertices[part.vertices].positions[i], 1.0f)));
      }
    }
    return out;
  };
  fv::scene::RenderScene before, after;
  fv::scene::flatten(*model, loaded->pose, glm::mat4(1.0f), before);
  fv::scene::flatten(read.model, {}, glm::mat4(1.0f), after);
  const auto was = cornersOf(before), is = cornersOf(after);
  ASSERT_EQ(was.size(), is.size());
  float furthest = 0.0f;
  for(size_t m = 0; m < was.size(); ++m) {
    EXPECT_EQ(is[m].count, was[m].count) << m;
    if(was[m].count > 0)
      furthest =
          std::max({furthest, glm::distance(is[m].box.min, was[m].box.min), glm::distance(is[m].box.max, was[m].box.max)});
  }
  EXPECT_LT(furthest, 1e-4f);  // a tenth of a millimetre

  // her left forearm bent: her body moves with it
  ASSERT_FALSE(read.model.skins.empty());
  const auto forearm = std::ranges::find_if(read.model.nodes, [](const auto& n) { return n.name == "l_forearm"; });
  ASSERT_NE(forearm, read.model.nodes.end());
  fv::scene::NodePose bent;
  for(const auto& node : read.model.nodes)
    bent.push_back(node.local);
  auto& joint = bent[size_t(forearm - read.model.nodes.begin())];
  joint       = joint * glm::rotate(glm::mat4(1.0f), 0.8f, glm::vec3(0, 0, 1));
  fv::scene::RenderScene moved;
  fv::scene::flatten(read.model, bent, glm::mat4(1.0f), moved);
  const auto now   = cornersOf(moved);
  float      moves = 0.0f;
  for(size_t m = 0; m < now.size(); ++m)
    if(now[m].count > 0)
      moves = std::max(moves, glm::distance(now[m].box.min, is[m].box.min) + glm::distance(now[m].box.max, is[m].box.max));
  EXPECT_GT(moves, 0.01f);  // a centimetre and more
}

// With FV_DAZ_LIBRARY naming a content folder: a store whose ceiling lights are Iray points with Light
// Profiles (IES webs in the library) loads them shaped by their webs, shining down
TEST(DazFigure, ASetsLightsAreShapedByTheirPhotometricWebs) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  const std::string asset = "Environments/Architecture/Pawngame/Japanese Adult Store/Scene Subsets/Adult Store.duf";
  if(!std::filesystem::exists(*root / asset))
    GTEST_SKIP() << "the library has no Japanese Adult Store";
  AssetStore   store(Library({*root}));
  const auto   started = std::chrono::steady_clock::now();
  const auto   loaded  = loadAsset(store, {.asset = asset}, {.maxTextureSize = 16});
  const double ms      = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  ASSERT_TRUE(loaded) << loaded.error();
  for(const std::string& note : loaded->notes)
    std::printf("  note: %s\n", note.c_str());
  fv::scene::RenderScene drawn;
  fv::scene::flatten(loaded->model, loaded->pose, glm::mat4(1.0f), drawn);
  size_t shaped = 0, down = 0;
  for(const auto& light : drawn.lights) {
    if(!light.light.profile)
      continue;
    ++shaped;
    down += light.direction.y < -0.5f ? 1 : 0;
    EXPECT_GT(light.light.intensity, 0.0f);
  }
  std::printf("the store: %zu lights, %zu shaped by a web, %zu of them shining down, in %.0f ms\n", drawn.lights.size(),
              shaped, down, ms);
  EXPECT_GT(shaped, 0u);
  EXPECT_EQ(down, shaped);
}

// With FV_DAZ_LIBRARY naming a content folder: a character whose file was saved against today's
// Genesis 9 has its joints where its shape's formulas put them, as its file's previews have them
TEST(DazFigure, ACharactersJointsStandWhereHerFileSaysTheyDo) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  AssetStore         store(Library({*root}));
  const AssetRequest request{.asset = "People/Genesis 9/Characters/IST Esme for G9.duf"};
  const auto         loaded = loadAsset(store, request);
  ASSERT_TRUE(loaded) << loaded.error();
  EXPECT_GE(loaded->shapedBy, 2u);
  const auto [compared, furthest] = furthestFromPreview(store, request.asset, loaded->model);
  EXPECT_GT(compared, 100u);
  EXPECT_LT(furthest, 1e-4f) << furthest;  // a tenth of a millimetre
}
