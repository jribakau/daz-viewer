#include "engine/daz/figure.hpp"
#include "engine/daz/follow.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>

using fv::daz::AssetRequest;
using fv::daz::AssetStore;
using fv::daz::Library;
using fv::daz::loadAsset;

namespace {
std::filesystem::path library() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_daz_figure";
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
         name.starts_with("Eye") || name.starts_with("Iris") || name.starts_with("Pupil") || name.starts_with("Sclera"))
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
  EXPECT_EQ(loaded->fitted, request.worn.size());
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
  ASSERT_EQ(fitted->fitted, 2u);  // the bodysuit and the boots
  // each worn vertex's distance from the body it's on
  const auto offBody = [](const fv::scene::Model& model) {
    std::vector<glm::uvec3> triangles;
    for(const auto& part : model.parts)
      if(part.vertices == 0)
        for(size_t i = 0; i + 2 < part.indices.size(); i += 3)
          triangles.emplace_back(part.indices[i], part.indices[i + 1], part.indices[i + 2]);
    const auto&                 body = model.vertices[0].vertices.positions;
    const fv::daz::SurfaceIndex surface(body, triangles);
    std::vector<float>          out;
    for(size_t set = 1; set < model.vertices.size(); ++set) {
      const auto& worn  = model.vertices[set].vertices.positions;
      const auto  bound = fv::daz::bindToSurface(surface, worn, {});
      for(size_t v = 0; v < worn.size(); ++v)
        out.push_back(glm::distance(worn[v], bound[v].weights.x * body[bound[v].corners.x]
                                                 + bound[v].weights.y * body[bound[v].corners.y]
                                                 + bound[v].weights.z * body[bound[v].corners.z]));
    }
    return out;
  };
  const std::vector<float> on = offBody(fitted->model), onBase = offBody(base->model);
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
