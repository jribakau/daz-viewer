#include "engine/daz/editable.hpp"
#include "engine/daz/figure.hpp"
#include "engine/daz/pose.hpp"
#include "engine/io/scene_file.hpp"
#include "engine/scene/flat_prop.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <functional>

using fv::daz::AssetRequest;
using fv::daz::AssetStore;
using fv::daz::EditableFigure;
using fv::daz::Library;
using fv::daz::loadAsset;
using fv::daz::ShapeValues;

namespace {
// A content folder of the test's own: tests run beside each other write their files apart
std::filesystem::path library() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_daz_editable"
                                     / testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::create_directories(path / "data");
  return path;
}
void write(const std::string& file, const std::string& text) {
  const std::filesystem::path path = library() / file;
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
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

double msSince(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

// A figure with an arm (two quads along x, the far one the arm's), its Morphs folder's dials: Long
// (the far end out a metre, and the arm's joint half that), Lift (the near end up), Tip (the far end
// up), Ctrl (a controller that drives Lift by twice its value), a joint corrective the arm's turn
// drives (pJCMArmUp), and one its file hides. A character sets Long to 1. It wears a shirt over the
// arm's end, and eyes by the near end with their own copy of Long.
void writeCharacter() {
  write("data/rig/rig.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 6, "values": [[0, 0, 0], [100, 0, 0], [200, 0, 0], [0, 0, 100], [100, 0, 100], [200, 0, 100]]},
      "polygon_material_groups": {"count": 1, "values": ["Skin"]},
      "polylist": {"count": 2, "values": [[0, 0, 0, 3, 4, 1], [0, 0, 1, 4, 5, 2]]}}],
    "node_library": [{"id": "Figure", "type": "figure"},
      {"id": "arm", "type": "bone", "parent": "#Figure", "center_point": [{"id": "x", "value": 100}]}],
    "modifier_library": [{"id": "SkinBinding", "skin": {"geometry": "#body", "joints": [
      {"id": "Figure", "node": "#Figure", "node_weights": {"values": [[0, 1], [3, 1], [1, 1], [4, 1]]}},
      {"id": "arm", "node": "#arm", "node_weights": {"values": [[1, 1], [4, 1], [2, 1], [5, 1]]}}]}}]})");
  write("data/rig/Morphs/Test/Shapes/Long.dsf", R"({"modifier_library": [
    {"id": "Long-0x1", "name": "Long", "parent": "#Figure", "channel": {"id": "value", "label": "Long Arm", "value": 0, "min": -1, "max": 1},
     "group": "/Full Body/People", "region": "Arms", "presentation": {"type": "Modifier/Shape"},
     "formulas": [{"output": "arm:#arm?center_point/x", "operations": [{"op": "push", "url": "Figure:#Long-0x1?value"}, {"op": "push", "val": 50}, {"op": "mult"}]}],
     "morph": {"vertex_count": 6, "deltas": {"values": [[2, 100, 0, 0], [5, 100, 0, 0]]}}}]})");
  write("data/rig/Morphs/Test/Shapes/Lift.dsf", R"({"modifier_library": [
    {"id": "Lift-0x2", "name": "Lift", "parent": "#Figure", "channel": {"id": "value", "value": 0},
     "morph": {"vertex_count": 6, "deltas": {"values": [[0, 0, 10, 0]]}}}]})");
  write("data/rig/Morphs/Test/Shapes/Tip.dsf", R"({"modifier_library": [
    {"id": "Tip", "name": "Tip", "parent": "#Figure", "channel": {"id": "value", "value": 0},
     "morph": {"vertex_count": 6, "deltas": {"values": [[5, 0, 10, 0]]}}}]})");
  write("data/rig/Morphs/Test/Shapes/Ctrl.dsf", R"({"modifier_library": [
    {"id": "Ctrl", "name": "Ctrl", "parent": "#Figure", "channel": {"id": "value", "value": 0},
     "formulas": [{"output": "Figure:#Lift-0x2?value", "operations": [{"op": "push", "url": "Figure:#Ctrl?value"}, {"op": "push", "val": 2}, {"op": "mult"}]}]}]})");
  write("data/rig/Morphs/Test/Shapes/pJCMArmUp.dsf", R"({"modifier_library": [
    {"id": "pJCMArmUp", "name": "pJCMArmUp", "parent": "#Figure", "channel": {"id": "value", "value": 0},
     "formulas": [{"output": "Figure:#pJCMArmUp?value", "operations": [{"op": "push", "url": "arm:#arm?rotation/z"}, {"op": "push", "val": 0.01}, {"op": "mult"}]}],
     "morph": {"vertex_count": 6, "deltas": {"values": [[4, 0, 0, 10]]}}}]})");
  write("data/rig/Morphs/Test/Shapes/Hidden.dsf", R"({"modifier_library": [
    {"id": "Hidden", "name": "Hidden", "parent": "#Figure", "channel": {"id": "value", "value": 0, "visible": false},
     "morph": {"vertex_count": 6, "deltas": {"values": [[0, 1, 0, 0]]}}}]})");
  // a dial whose deltas only the eyes' copy holds (Genesis 9's Eye Pupils Dilate), and a switch: on
  // untouched, with nothing of its own
  write("data/rig/Morphs/Test/Shapes/Dilate.dsf", R"({"modifier_library": [
    {"id": "Dilate", "name": "Dilate", "parent": "#Figure", "channel": {"id": "value", "value": 0}}]})");
  write("data/rig/Morphs/Test/Shapes/Switch.dsf", R"({"modifier_library": [
    {"id": "Switch", "name": "Switch", "parent": "#Figure", "channel": {"id": "value", "value": 1}}]})");
  write("data/character.duf", R"({"scene": {"nodes": [
    {"id": "Figure", "url": "/data/rig/rig.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/rig/rig.dsf#body"}]}],
    "modifiers": [{"id": "Long", "url": "/data/rig/Morphs/Test/Shapes/Long.dsf#Long-0x1", "channel": {"id": "value", "current_value": 1}},
                  {"id": "SkinBinding", "url": "/data/rig/rig.dsf#SkinBinding"}]}})");
  // over the arm's end, over the middle of the arm's quad, and over the joint
  write("data/shirt/shirt.dsf", R"({"geometry_library": [{"id": "shirt", "type": "polygon_mesh",
      "vertices": {"count": 3, "values": [[200, 1, 0], [150, 1, 50], [100, 1, 50]]},
      "polygon_material_groups": {"count": 1, "values": ["Cloth"]}, "polylist": {"count": 1, "values": [[0, 0, 0, 1, 2]]}}],
    "node_library": [{"id": "Shirt", "type": "figure"}],
    "modifier_library": [{"id": "SkinBinding", "skin": {"geometry": "#shirt", "joints": [
      {"id": "arm", "node": "#arm", "node_weights": {"values": [[0, 1], [1, 1], [2, 1]]}}]}}]})");
  write("data/shirt.duf", R"({"scene": {"nodes": [
    {"id": "Shirt", "url": "/data/shirt/shirt.dsf#Shirt", "geometries": [{"id": "Shirt-1", "url": "/data/shirt/shirt.dsf#shirt"}]}]}})");
  write("data/eyes/eyes.dsf", R"({"geometry_library": [{"id": "eyes", "type": "polygon_mesh",
      "vertices": {"count": 3, "values": [[0, 1, 0], [10, 1, 0], [0, 1, 10]]},
      "polygon_material_groups": {"count": 1, "values": ["Eye"]}, "polylist": {"count": 1, "values": [[0, 0, 0, 1, 2]]}}],
    "node_library": [{"id": "Eyes", "type": "figure"}]})");
  write("data/eyes/Morphs/Test/Long.dsf", R"({"modifier_library": [
    {"id": "Long-0x9", "name": "Long", "parent": "#Eyes", "channel": {"id": "value", "value": 0},
     "morph": {"vertex_count": 3, "deltas": {"values": [[0, 0, 0, 7]]}}}]})");
  write("data/eyes/Morphs/Test/Dilate.dsf", R"({"modifier_library": [
    {"id": "Dilate", "name": "Dilate", "parent": "#Eyes", "channel": {"id": "value", "value": 0},
     "morph": {"vertex_count": 3, "deltas": {"values": [[1, 0, 3, 0]]}}}]})");
  write("data/eyes.duf", R"({"scene": {"nodes": [
    {"id": "Eyes", "label": "Test Eyes", "url": "/data/eyes/eyes.dsf#Eyes", "geometries": [{"id": "Eyes-1", "url": "/data/eyes/eyes.dsf#eyes"}]}]}})");
}

const AssetRequest kCharacter{.asset = "data/character.duf", .worn = {{.asset = "data/shirt.duf"}, {.asset = "data/eyes.duf"}}};

// The positions of a model's vertex set, as it holds them
const std::vector<glm::vec3>& positionsOf(const fv::scene::Model& model, size_t set) {
  return model.vertices[set].vertices.positions;
}
}  // namespace

TEST(DazEditable, ItsDialsAreNamedAndListedAsTheOldAppNamedAndListedThem) {
  writeCharacter();
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, kCharacter);
  ASSERT_TRUE(loaded) << loaded.error();
  ASSERT_TRUE(loaded->figure);
  const EditableFigure& figure = *loaded->figure;
  // the character's dial by its id, as a scene names it; the rest by their files' names
  EXPECT_EQ(figure.nameOf("long"), "Long-0x1");
  EXPECT_EQ(figure.nameOf("Lift-0x2"), "Lift");
  EXPECT_EQ(figure.nameOf("lift"), "Lift");
  EXPECT_EQ(figure.nameOf("Frown"), "");
  EXPECT_EQ(figure.loadedValue("Long-0x1"), 1.0f);
  EXPECT_EQ(figure.loadedValue("Lift"), 0.0f);
  EXPECT_EQ(figure.restValues(), (fv::daz::DialValues{{"Long-0x1", 0.0f}}));
  // one it hasn't (a product not installed here) kept as it came, to be saved back
  fv::daz::DialValues values{{"lift", 0.5f}, {"Frown", 1.0f}};
  EXPECT_EQ(figure.named(values), std::vector<std::string>{"Frown"});
  EXPECT_EQ(values, (fv::daz::DialValues{{"Frown", 1.0f}, {"Lift", 0.5f}}));

  // listed: not the joint corrective, nor what its file hides; the character's as hers, with its label,
  // its folder, its range and the eyes' copy
  std::vector<std::string> names;
  for(const fv::daz::DialInfo& dial : figure.dials())
    names.push_back(dial.name);
  std::ranges::sort(names);
  EXPECT_EQ(names, (std::vector<std::string>{"Ctrl", "Dilate", "Lift", "Long-0x1", "Switch", "Tip"}));
  const auto long_ = std::ranges::find(figure.dials(), "Long-0x1", &fv::daz::DialInfo::name);
  ASSERT_NE(long_, figure.dials().end());
  EXPECT_EQ(long_->label, "Long Arm");
  EXPECT_EQ(long_->folder, "Shapes");
  EXPECT_EQ(long_->group, "/Full Body/People");
  EXPECT_EQ(long_->region, "Arms");
  EXPECT_EQ(long_->presentation, "Modifier/Shape");
  EXPECT_EQ(long_->min, -1.0f);
  EXPECT_TRUE(long_->character);
  EXPECT_EQ(long_->loaded, 1.0f);
  EXPECT_EQ(long_->items, std::vector<std::string>{"Test Eyes"});  // by the item's label
  EXPECT_TRUE(std::ranges::find(figure.dials(), "Ctrl", &fv::daz::DialInfo::name)->moves);
  // a dial only the eyes' copy gives deltas moves them; a switch moves what reads it
  const auto dilate = std::ranges::find(figure.dials(), "Dilate", &fv::daz::DialInfo::name);
  EXPECT_FALSE(dilate->moves);
  EXPECT_EQ(dilate->items, std::vector<std::string>{"Test Eyes"});
  EXPECT_TRUE(std::ranges::find(figure.dials(), "Switch", &fv::daz::DialInfo::name)->moves);
  // a label made of a name where its file gives none, as the old app made it
  EXPECT_EQ(std::ranges::find(figure.dials(), "Lift", &fv::daz::DialInfo::name)->label, "Lift");
  EXPECT_EQ(fv::daz::prettyDialLabel("Genesis9_BodyHeavy"), "Body Heavy");
  EXPECT_EQ(fv::daz::prettyDialLabel("Genesis8Female__eCTRLSmile"), "e CTRLSmile");
  EXPECT_EQ(fv::daz::prettyDialLabel("blendShape2.Jaw_Open"), "Jaw Open");
  EXPECT_EQ(fv::daz::prettyDialLabel("morph_noseWide"), "nose Wide");
  EXPECT_EQ(fv::daz::prettyDialLabel("GenesisFace"), "Genesis Face");  // not a tool's prefix
  EXPECT_EQ(fv::daz::prettyDialLabel("morph_"), "morph_");
}

TEST(DazEditable, ADialWhoseDeltasOnlyAnItemsCopyHoldsMovesThatItem) {
  writeCharacter();
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, kCharacter);
  ASSERT_TRUE(loaded) << loaded.error();
  const auto dilated = loaded->figure->reshape(store, {.dials = {{"Dilate", 1.0f}}}, loaded->model, loaded->shape.get());
  EXPECT_TRUE(dilated.notes.empty()) << dilated.notes[0];
  // the eyes (the third set) moved by their copy, 3 cm up; the body and the shirt kept
  const auto& eyes = positionsOf(dilated.model, 2);
  const auto& was  = positionsOf(loaded->model, 2);
  ASSERT_EQ(eyes.size(), was.size());
  size_t moved = 0;
  for(size_t v = 0; v < eyes.size(); ++v)
    if(eyes[v] != was[v]) {
      ++moved;
      EXPECT_NEAR(eyes[v].y - was[v].y, 0.03f, 1e-6f);
    }
  EXPECT_EQ(moved, 1u);
  EXPECT_EQ(dilated.model.vertices.item(0), loaded->model.vertices.item(0));
  EXPECT_EQ(dilated.model.vertices.item(1), loaded->model.vertices.item(1));
  // as a load at it makes them
  AssetRequest request = kCharacter;
  request.morphs       = {{"Dilate", 1.0f}};
  const auto expected  = loadAsset(store, request);
  ASSERT_TRUE(expected) << expected.error();
  EXPECT_EQ(eyes, positionsOf(expected->model, 2));
}

TEST(DazEditable, WhatAFigureReadsGoesWithItNotWithTheStore) {
  writeCharacter();
  AssetStore store(Library({library()}));
  const auto first = loadAsset(store, kCharacter);
  ASSERT_TRUE(first) << first.error();
  EXPECT_EQ(first->figure->reshape(store, {.dials = {{"Tip", 0.2f}}}, first->model, first->shape.get()).read, 1u);
  // another figure of the same files reads them for itself: none is kept by the store for the next
  const auto second = loadAsset(store, kCharacter);
  ASSERT_TRUE(second) << second.error();
  EXPECT_EQ(second->figure->reshape(store, {.dials = {{"Tip", 0.2f}}}, second->model, second->shape.get()).read, 1u);
}

TEST(DazEditable, AReshapeMakesWhatALoadAtItsValuesMakes) {
  writeCharacter();
  AssetStore   store(Library({library()}));
  const auto   loaded = loadAsset(store, kCharacter);
  AssetRequest lifted = kCharacter;
  lifted.morphs       = {{"Lift", 1.0f}, {"Tip", 0.5f}};
  lifted.pose         = {{.bone = "arm", .motion = fv::daz::Motion::Rotation, .axis = 2, .value = 50.0f}};
  const auto expected = loadAsset(store, lifted);
  ASSERT_TRUE(loaded) << loaded.error();
  ASSERT_TRUE(expected) << expected.error();
  const ShapeValues values{.dials = {{"Lift", 1.0f}, {"Tip", 0.5f}}, .pose = lifted.pose};
  const auto        reshaped = loaded->figure->reshape(store, values, loaded->model, loaded->shape.get());
  EXPECT_TRUE(reshaped.notes.empty()) << reshaped.notes[0];
  ASSERT_EQ(reshaped.model.vertices.size(), expected->model.vertices.size());
  for(size_t set = 0; set < reshaped.model.vertices.size(); ++set)
    EXPECT_EQ(positionsOf(reshaped.model, set), positionsOf(expected->model, set)) << set;
  ASSERT_EQ(reshaped.pose.size(), expected->pose.size());
  for(size_t n = 0; n < reshaped.pose.size(); ++n)
    EXPECT_EQ(reshaped.pose[n], expected->pose[n]) << n;
  for(size_t n = 0; n < reshaped.model.nodes.size(); ++n)
    EXPECT_EQ(reshaped.model.nodes[n].local, expected->model.nodes[n].local) << n;
  // the corrective the arm's turn drives moved the body, though no list shows it
  EXPECT_NE(positionsOf(reshaped.model, 0), positionsOf(loaded->model, 0));
  EXPECT_EQ(reshaped.shape->values, values);
  // and back at the load's values, as it loaded
  const auto back = loaded->figure->reshape(store, loaded->shape->values, reshaped.model, reshaped.shape.get());
  for(size_t set = 0; set < back.model.vertices.size(); ++set)
    EXPECT_EQ(positionsOf(back.model, set), positionsOf(loaded->model, set)) << set;
}

TEST(DazEditable, AReshapeSharesWhatComesOutTheSame) {
  writeCharacter();
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, kCharacter);
  ASSERT_TRUE(loaded) << loaded.error();
  const fv::scene::Model& model = loaded->model;
  // the same values: every mesh kept, the very same vertex sets
  const auto same = loaded->figure->reshape(store, loaded->shape->values, model, loaded->shape.get());
  EXPECT_EQ(same.kept, 3u);
  for(size_t set = 0; set < model.vertices.size(); ++set)
    EXPECT_EQ(same.model.vertices.item(set), model.vertices.item(set)) << set;
  EXPECT_TRUE(same.model.parts.shares(model.parts));
  // the arm's tip up: the body and the shirt over it made again, the eyes by the near end kept
  const auto tip = loaded->figure->reshape(store, {.dials = {{"Tip", 1.0f}}}, model, loaded->shape.get());
  EXPECT_NE(tip.model.vertices.item(0), model.vertices.item(0));
  EXPECT_NE(tip.model.vertices.item(1), model.vertices.item(1));
  EXPECT_EQ(tip.model.vertices.item(2), model.vertices.item(2));
  EXPECT_EQ(tip.kept, 1u);
  // a vertex set made again shares its skin's weights
  EXPECT_TRUE(tip.model.vertices[0].influences.shares(model.vertices[0].influences));
}

TEST(DazEditable, AControllersFormulasDriveTheDialsItMoves) {
  writeCharacter();
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, kCharacter);
  ASSERT_TRUE(loaded) << loaded.error();
  const auto byController = loaded->figure->reshape(store, {.dials = {{"Ctrl", 0.25f}}}, loaded->model, loaded->shape.get());
  const auto byHand = loaded->figure->reshape(store, {.dials = {{"Lift", 0.5f}}}, loaded->model, loaded->shape.get());
  EXPECT_EQ(positionsOf(byController.model, 0), positionsOf(byHand.model, 0));
  // Lift applied at half, by what drives it
  const auto& dials = loaded->figure->dials();
  const auto  lift  = size_t(std::ranges::find(dials, "Lift", &fv::daz::DialInfo::name) - dials.begin());
  ASSERT_LT(lift, byController.shape->applied.size());
  EXPECT_FLOAT_EQ(byController.shape->applied[lift], 0.5f);
}

TEST(DazEditable, ADialsDeltasAreReadTheFirstTimeItIsUsed) {
  writeCharacter();
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, kCharacter);
  ASSERT_TRUE(loaded) << loaded.error();
  const auto first = loaded->figure->reshape(store, {.dials = {{"Tip", 0.2f}}}, loaded->model, loaded->shape.get());
  EXPECT_EQ(first.read, 1u);
  const auto again = loaded->figure->reshape(store, {.dials = {{"Tip", 0.4f}}}, first.model, first.shape.get());
  EXPECT_EQ(again.read, 0u);
}

TEST(DazEditable, AFiguresHdDialsDetailIsMadeAgainOnlyWhenTheyChange) {
  write("data/subd/subd.dsf", R"({"geometry_library": [{"id": "body", "type": "subdivision_surface", "edge_interpolation_mode": "edges_only",
      "vertices": {"count": 4, "values": [[0, 0, 0], [100, 0, 0], [100, 100, 0], [0, 100, 0]]},
      "polygon_material_groups": {"count": 1, "values": ["Skin"]}, "polylist": {"count": 1, "values": [[0, 0, 0, 1, 2, 3]]}}],
    "node_library": [{"id": "Figure", "type": "figure"}]})");
  write("data/subd/Morphs/Test/Shapes/Detail.dsf", R"({"modifier_library": [
    {"id": "Detail", "name": "Detail", "parent": "#Figure", "channel": {"id": "value", "value": 0},
     "morph": {"vertex_count": 4, "deltas": {"values": [[0, -10, -10, 0]]}, "hd_url": "/data/subd/Morphs/Test/Shapes/detail.dhdm"}}]})");
  write("data/subd/Morphs/Test/Shapes/Pull.dsf", R"({"modifier_library": [
    {"id": "Pull", "name": "Pull", "parent": "#Figure", "channel": {"id": "value", "value": 0},
     "morph": {"vertex_count": 4, "deltas": {"values": [[2, 10, 10, 0]]}}}]})");
  // one level, one face, one edit: the middle of the edge from corner 1 to 2, 4 along the normal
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
  write("data/subd/Morphs/Test/Shapes/detail.dhdm", dhdm + level);
  write("data/subd.duf", R"({"scene": {"nodes": [
    {"id": "Figure", "url": "/data/subd/subd.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/subd/subd.dsf#body"}]}]}})");
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, {.asset = "data/subd.duf", .morphs = {{"Detail", 0.5f}}}, {.subdivision = 1});
  ASSERT_TRUE(loaded) << loaded.error();
  const auto& body = loaded->model.vertices[0];
  ASSERT_TRUE(body.detail);
  // another dial moves the cage: its detail kept; the HD dial moved: detail made again
  const auto pulled =
      loaded->figure->reshape(store, {.dials = {{"Detail", 0.5f}, {"Pull", 1.0f}}}, loaded->model, loaded->shape.get());
  EXPECT_EQ(pulled.model.vertices[0].detail, body.detail);
  EXPECT_NE(pulled.model.vertices[0].vertices.positions, body.vertices.positions);
  const auto more = loaded->figure->reshape(store, {.dials = {{"Detail", 1.0f}}}, loaded->model, loaded->shape.get());
  ASSERT_TRUE(more.model.vertices[0].detail);
  EXPECT_NE(more.model.vertices[0].detail, body.detail);
  EXPECT_EQ(more.detailedBy, 1u);
  const auto none = loaded->figure->reshape(store, {.dials = {{"Detail", 0.0f}}}, loaded->model, loaded->shape.get());
  EXPECT_FALSE(none.model.vertices[0].detail);
}

TEST(DazEditable, ABodysGirthSliderPushesItsSkinFromItsBonesAxis) {
  // a waist: two quads round a spine bone along y, all their vertices the spine's
  write("data/torso/torso.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 4, "values": [[-10, 0, 0], [10, 0, 0], [10, 20, 0], [-10, 20, 0]]},
      "polygon_material_groups": {"count": 1, "values": ["Skin"]}, "polylist": {"count": 1, "values": [[0, 0, 0, 1, 2, 3]]}}],
    "node_library": [{"id": "Figure", "type": "figure"},
      {"id": "spine1", "type": "bone", "parent": "#Figure", "center_point": [{"id": "y", "value": 0}], "end_point": [{"id": "y", "value": 20}]}],
    "modifier_library": [{"id": "SkinBinding", "skin": {"geometry": "#body", "joints": [
      {"id": "spine1", "node": "#spine1", "node_weights": {"values": [[0, 1], [1, 1], [2, 1], [3, 1]]}}]}}]})");
  write("data/torso.duf", R"({"scene": {"nodes": [
    {"id": "Figure", "url": "/data/torso/torso.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/torso/torso.dsf#body"}]}]}})");
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, {.asset = "data/torso.duf"});
  ASSERT_TRUE(loaded) << loaded.error();
  const auto waist = std::ranges::find(loaded->figure->dials(), "fv_shape_waist", &fv::daz::DialInfo::name);
  ASSERT_NE(waist, loaded->figure->dials().end());
  EXPECT_EQ(waist->presentation, fv::daz::kBodySlider);
  EXPECT_EQ(waist->min, -1.0f);
  const auto wider = loaded->figure->reshape(store, {.dials = {{"fv_shape_waist", 1.0f}}}, loaded->model, loaded->shape.get());
  // each vertex 22% further from the spine, along x alone
  const auto& rest = positionsOf(loaded->model, 0);
  const auto& now  = positionsOf(wider.model, 0);
  ASSERT_EQ(now.size(), rest.size());
  for(size_t v = 0; v < now.size(); ++v) {
    EXPECT_NEAR(now[v].x, rest[v].x * 1.22f, 1e-5f) << v;
    EXPECT_NEAR(now[v].y, rest[v].y, 1e-6f) << v;
  }
}

// With FV_DAZ_LIBRARY naming a content folder: Leyla 9 as her sample scene has her (her clothes, her
// hair, subdivided twice), reshaped as a slider's drag reshapes her, a step at a time, and how long each
// step takes
TEST(DazEditable, LeylaIsReshapedFastEnoughToFollowASlider) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  const fv::io::SceneFile scene =
      fv::io::readSceneFile(std::filesystem::path(__FILE__).parent_path() / "../../../samples/Leyla 9.fvscene");
  ASSERT_TRUE(scene.ok()) << scene.error;
  ASSERT_FALSE(scene.props.empty());
  const fv::io::SceneProp& prop = scene.props.front();
  AssetRequest request{.asset = prop.asset, .morphs = prop.morphs, .choices = prop.choices, .edits = prop.materials};
  for(const auto& worn : prop.worn)
    request.worn.push_back(
        {.asset = worn.asset, .color = worn.color.value_or(""), .key = worn.key, .label = worn.label, .id = worn.id});
  for(const auto& value : prop.pose)
    request.pose.push_back(
        {.bone = value.bone, .motion = fv::daz::Motion(value.kind), .axis = value.axis, .value = value.value});
  AssetStore   store(Library({*root}));
  const auto   started = std::chrono::steady_clock::now();
  const auto   loaded  = loadAsset(store, request, {.subdivision = scene.subdivision.value_or(0)});
  const double loadMs  = msSince(started);
  ASSERT_TRUE(loaded) << loaded.error();
  ASSERT_TRUE(loaded->figure);
  size_t points = 0;
  for(const auto& set : loaded->model.vertices)
    points += set.vertices.positions.size();
  std::printf("Leyla 9's scene: %zu vertex sets, %zu points shaped, %zu dials listed; loaded in %.0f ms\n",
              loaded->model.vertices.size(), points, loaded->figure->dials().size(), loadMs);

  // a drag of a body dial and of a face dial, from the scene's values, ten steps each: the first reads
  // its deltas, the rest are what a drag's steps cost
  for(const std::string dial : {"body_bs_ProportionChestWidth", "head_bs_ProportionNeckLength"}) {
    ASSERT_FALSE(loaded->figure->nameOf(dial).empty()) << dial;
    std::shared_ptr<const fv::daz::Shape> made  = loaded->shape;
    fv::scene::Model                      model = loaded->model;
    std::vector<double>                   steps;
    size_t                                kept = 0, read = 0;
    for(int step = 1; step <= 10; ++step) {
      ShapeValues values                         = made->values;
      values.dials[loaded->figure->nameOf(dial)] = 0.1f * float(step);
      const auto at                              = std::chrono::steady_clock::now();
      auto       reshaped                        = loaded->figure->reshape(store, values, model, made.get());
      steps.push_back(msSince(at));
      kept += reshaped.kept;
      read += reshaped.read;
      model = std::move(reshaped.model);
      made  = std::move(reshaped.shape);
    }
    std::vector<double> later(steps.begin() + 1, steps.end());
    std::ranges::sort(later);
    std::printf(
        "  %s dragged: first step %.1f ms (%zu dials' deltas read), then %.1f ms median, %.1f ms the most; "
        "%zu meshes kept over its steps\n",
        dial.c_str(), steps.front(), read, later[later.size() / 2], later.back(), kept);
    EXPECT_LT(later[later.size() / 2], 100.0);
  }

  // Genesis 9's Eye Pupils Dilate: no deltas of its own, its eyes' copy moves them
  const std::string dilate = loaded->figure->nameOf("facs_bs_EyePupilsDilate");
  ASSERT_FALSE(dilate.empty());
  const auto info = std::ranges::find(loaded->figure->dials(), dilate, &fv::daz::DialInfo::name);
  ASSERT_NE(info, loaded->figure->dials().end()) << dilate;
  ASSERT_FALSE(info->items.empty());
  std::printf("  %s moves %s\n", info->label.c_str(), info->items.front().c_str());
  ShapeValues values   = loaded->shape->values;
  values.dials[dilate] = 1.0f;
  const auto at        = std::chrono::steady_clock::now();
  const auto dilated   = loaded->figure->reshape(store, values, loaded->model, loaded->shape.get());
  size_t     moved     = 0;
  for(size_t set = 0; set < dilated.model.vertices.size(); ++set)
    moved += dilated.model.vertices.item(set) != loaded->model.vertices.item(set) ? 1 : 0;
  std::printf("  dilated in %.1f ms: %zu of %zu vertex sets made again\n", msSince(at), moved, dilated.model.vertices.size());
  EXPECT_GE(moved, 1u);
  EXPECT_LT(moved, dilated.model.vertices.size());
}

// With FV_DAZ_LIBRARY naming a content folder: Leyla 9 flattened as the session draws her (her skinned
// sets in her own space), then a drag of a body dial and of her left upper arm, each step flattened on the
// last: what each makes again, and why (her model's set made again by the reshape, or its joints moved)
TEST(DazEditable, LeylasDragsFlattenOnlyTheSetsTheyMove) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  const fv::io::SceneFile scene =
      fv::io::readSceneFile(std::filesystem::path(__FILE__).parent_path() / "../../../samples/Leyla 9.fvscene");
  ASSERT_TRUE(scene.ok()) << scene.error;
  const fv::io::SceneProp& prop = scene.props.front();
  AssetRequest request{.asset = prop.asset, .morphs = prop.morphs, .choices = prop.choices, .edits = prop.materials};
  for(const auto& worn : prop.worn)
    request.worn.push_back(
        {.asset = worn.asset, .color = worn.color.value_or(""), .key = worn.key, .label = worn.label, .id = worn.id});
  for(const auto& value : prop.pose)
    request.pose.push_back(
        {.bone = value.bone, .motion = fv::daz::Motion(value.kind), .axis = value.axis, .value = value.value});
  AssetStore store(Library({*root}));
  const auto loaded = loadAsset(store, request, {.subdivision = scene.subdivision.value_or(0)});
  ASSERT_TRUE(loaded) << loaded.error();
  const fv::scene::FlattenOptions options{.skinInPlace = true};
  const auto                      named = [&](const fv::scene::Model& model, size_t set) {
    for(const auto& part : model.parts)
      if(part.vertices == set)
        return model.materials[part.material].name;
    return std::string("?");
  };

  const auto drag = [&](const std::string& what, const std::function<void(ShapeValues&, int)>& step) {
    std::shared_ptr<const fv::daz::Shape> made  = loaded->shape;
    fv::scene::Model                      model = loaded->model;
    std::shared_ptr<const fv::scene::FlatProp> flat = fv::scene::flattenProp(model, loaded->pose, glm::mat4(1.0f), options);
    std::vector<double> times;
    size_t              setsMade = 0, itemsMade = 0;
    std::string         madeNames;
    for(int s = 1; s <= 6; ++s) {
      ShapeValues values = made->values;
      step(values, s);
      auto       reshaped = loaded->figure->reshape(store, values, model, made.get());
      const auto at       = std::chrono::steady_clock::now();
      auto       next     = fv::scene::flattenProp(reshaped.model, reshaped.pose, glm::mat4(1.0f), options, flat.get());
      times.push_back(msSince(at));
      setsMade += next->made;
      for(size_t set = 0; set < reshaped.model.vertices.size(); ++set) {
        const bool item = reshaped.model.vertices.item(set) != model.vertices.item(set);
        itemsMade += item ? 1 : 0;
        if(s == 2 && next->scene.vertices.item(set) != flat->scene.vertices.item(set))
          madeNames += std::format(" {}{}", named(reshaped.model, set), item ? "" : " (its joints)");
      }
      model = std::move(reshaped.model);
      made  = std::move(reshaped.shape);
      flat  = std::move(next);
    }
    std::ranges::sort(times);
    std::printf(
        "  %s: %zu of %zu sets flattened again over 6 steps (%zu made again by the reshape), %.1f ms median a step;"
        " a step makes:%s\n",
        what.c_str(), setsMade, 6 * model.vertices.size(), itemsMade, times[times.size() / 2], madeNames.c_str());
    return setsMade;
  };
  const std::string chest = loaded->figure->nameOf("body_bs_ProportionChestWidth");
  ASSERT_FALSE(chest.empty());
  drag("a body dial", [&](ShapeValues& values, int s) { values.dials[chest] = 0.1f * float(s); });
  const size_t posed = drag("her left upper arm", [&](ShapeValues& values, int s) {
    const fv::daz::PoseValue bend{.bone = "l_upperarm", .motion = fv::daz::Motion::Rotation, .axis = 2, .value = -5.0f * float(s)};
    fv::daz::applyPose(values, loaded->figure->poseRig(), std::span(&bend, 1));
  });
  EXPECT_LT(posed, 6 * loaded->model.vertices.size());  // something of her stays as it was
}
