// What a figure wears, put on and taken off without reading the figure again: fitted to its shape as a
// load fits it, its items' keys and pieces, its own dials, the same garment replaced, its colours
#include "engine/daz/wardrobe.hpp"

#include "engine/daz/figure.hpp"
#include "engine/daz/pose_clip.hpp"
#include "engine/daz/restyle.hpp"
#include "engine/io/image_write.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <format>
#include <fstream>

using fv::daz::AssetRequest;
using fv::daz::AssetStore;
using fv::daz::EditableFigure;
using fv::daz::Library;
using fv::daz::loadAsset;
using fv::daz::LoadedAsset;
using fv::daz::Wearer;

namespace {
// A content folder of the test's own: tests run beside each other write their files apart
std::filesystem::path library() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_daz_wardrobe"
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

// A figure with an arm (two quads along x, the far one the arm's) and a dial Long (the far end out a
// metre, the arm's joint half that) its character sets; eyes that are part of it; a shirt over the
// arm's end with its own copy of Long, a dial of its own (Loosen Neck), a corrective and its colour;
// a second file of the same shirt (Shirt Red); a hair of two pieces, a cap and a fringe, whose file
// sets the fringe's style dial (its Morphs folder the cap's too: a dial is a mesh's by its vertex count)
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
    {"id": "Long-0x1", "name": "Long", "parent": "#Figure", "channel": {"id": "value", "value": 0, "min": -1, "max": 1},
     "formulas": [{"output": "arm:#arm?center_point/x", "operations": [{"op": "push", "url": "Figure:#Long-0x1?value"}, {"op": "push", "val": 50}, {"op": "mult"}]}],
     "morph": {"vertex_count": 6, "deltas": {"values": [[2, 100, 0, 0], [5, 100, 0, 0]]}}}]})");
  write("data/character.duf", R"({"scene": {"nodes": [
    {"id": "Figure", "url": "/data/rig/rig.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/rig/rig.dsf#body"}]}],
    "modifiers": [{"id": "Long", "url": "/data/rig/Morphs/Test/Shapes/Long.dsf#Long-0x1", "channel": {"id": "value", "current_value": 1}},
                  {"id": "SkinBinding", "url": "/data/rig/rig.dsf#SkinBinding"}]}})");
  write("data/eyes/eyes.dsf", R"({"geometry_library": [{"id": "eyes", "type": "polygon_mesh",
      "vertices": {"count": 3, "values": [[0, 1, 0], [10, 1, 0], [0, 1, 10]]},
      "polygon_material_groups": {"count": 1, "values": ["Eye Left"]}, "polylist": {"count": 1, "values": [[0, 0, 0, 1, 2]]}}],
    "node_library": [{"id": "Eyes", "type": "figure"}]})");
  write("data/eyes.duf", R"({"scene": {"nodes": [
    {"id": "Eyes", "label": "Test Eyes", "url": "/data/eyes/eyes.dsf#Eyes", "geometries": [{"id": "Eyes-1", "url": "/data/eyes/eyes.dsf#eyes"}]}]}})");
  // over the arm's end, over the middle of the arm's quad, and over the joint
  write("data/shirt/shirt.dsf", R"({"geometry_library": [{"id": "shirt", "type": "polygon_mesh",
      "vertices": {"count": 3, "values": [[200, 1, 0], [150, 1, 50], [100, 1, 50]]},
      "polygon_material_groups": {"count": 1, "values": ["Cloth"]}, "polylist": {"count": 1, "values": [[0, 0, 0, 1, 2]]}}],
    "node_library": [{"id": "Shirt", "type": "figure"}],
    "modifier_library": [{"id": "SkinBinding", "skin": {"geometry": "#shirt", "joints": [
      {"id": "arm", "node": "#arm", "node_weights": {"values": [[0, 1], [1, 1], [2, 1]]}}]}}]})");
  write("data/shirt/Morphs/Test/Long.dsf", R"({"modifier_library": [
    {"id": "Long-0x7", "name": "Long", "parent": "#Shirt", "channel": {"id": "value", "value": 0},
     "morph": {"vertex_count": 3, "deltas": {"values": [[0, 100, 0, 0]]}}}]})");
  write("data/shirt/Morphs/Test/body_bs_LoosenNeck.dsf", R"({"modifier_library": [
    {"id": "body_bs_LoosenNeck", "name": "body_bs_LoosenNeck", "parent": "#Shirt", "channel": {"id": "value", "value": 0, "min": 0, "max": 1},
     "morph": {"vertex_count": 3, "deltas": {"values": [[1, 0, 5, 0]]}}}]})");
  write("data/shirt/Morphs/Test/pJCMShirtBend.dsf", R"({"modifier_library": [
    {"id": "pJCMShirtBend", "name": "pJCMShirtBend", "parent": "#Shirt", "channel": {"id": "value", "value": 0},
     "morph": {"vertex_count": 3, "deltas": {"values": [[2, 0, 5, 0]]}}}]})");
  write("data/shirt.duf", R"({"scene": {"nodes": [
    {"id": "Shirt", "label": "Test Shirt", "url": "/data/shirt/shirt.dsf#Shirt", "geometries": [{"id": "Shirt-1", "url": "/data/shirt/shirt.dsf#shirt"}]}],
    "materials": [{"id": "Cloth", "geometry": "#Shirt-1", "groups": ["Cloth"],
      "diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color", "value": [1, 1, 1]}}}]}})");
  write("data/Shirt Red.duf", R"({"scene": {"nodes": [
    {"id": "Shirt", "label": "Red Shirt", "url": "/data/shirt/shirt.dsf#Shirt", "geometries": [{"id": "Shirt-1", "url": "/data/shirt/shirt.dsf#shirt"}]}]}})");
  write("data/Shirt Blue.duf",
        R"({"scene": {"animations": [{"url": "name://@selection#materials/Cloth:?diffuse/value", "keys": [[0, [0, 0, 1]]]}]}})");
  write("data/hair/hair.dsf", R"({"geometry_library": [
      {"id": "cap", "type": "polygon_mesh", "vertices": {"count": 3, "values": [[0, 2, 0], [10, 2, 0], [0, 2, 10]]},
       "polygon_material_groups": {"count": 1, "values": ["Cap"]}, "polylist": {"count": 1, "values": [[0, 0, 0, 1, 2]]}},
      {"id": "fringe", "type": "polygon_mesh", "vertices": {"count": 4, "values": [[0, 3, 0], [10, 3, 0], [10, 3, 10], [0, 3, 10]]},
       "polygon_material_groups": {"count": 1, "values": ["Hair"]}, "polylist": {"count": 1, "values": [[0, 0, 0, 1, 2, 3]]}}],
    "node_library": [{"id": "Cap", "type": "figure"}, {"id": "Fringe", "type": "figure"}]})");
  write("data/hair/Morphs/Test/Style.dsf", R"({"modifier_library": [
    {"id": "Style", "name": "Style", "parent": "#Fringe", "channel": {"id": "value", "value": 0},
     "morph": {"vertex_count": 4, "deltas": {"values": [[0, 0, 0, 4]]}}}]})");
  write("data/hair.duf", R"({"scene": {"nodes": [
    {"id": "Cap", "label": "Hair Cap", "url": "/data/hair/hair.dsf#Cap", "geometries": [{"id": "Cap-1", "url": "/data/hair/hair.dsf#cap"}]},
    {"id": "Fringe", "label": "Hair Fringe", "url": "/data/hair/hair.dsf#Fringe", "geometries": [{"id": "Fringe-1", "url": "/data/hair/hair.dsf#fringe"}]}],
    "modifiers": [{"id": "Style", "url": "/data/hair/Morphs/Test/Style.dsf#Style", "channel": {"id": "value", "current_value": 0.5}}]}})");
}

// The figure a document keeps of `loaded`, at the shape it was loaded at
Wearer wearerOf(const LoadedAsset& loaded, const std::string& asset = "data/character.duf") {
  return {.figure    = loaded.figure,
          .model     = std::make_shared<const fv::scene::Model>(loaded.model),
          .shape     = loaded.shape,
          .materials = loaded.materials,
          .values    = loaded.shape->values,
          .asset     = asset};
}

const std::vector<glm::vec3>& positionsOf(const fv::scene::Model& model, size_t set) {
  return model.vertices[set].vertices.positions;
}

// The vertex set of item `key`'s first mesh
size_t setOf(const EditableFigure& figure, const std::string& key) {
  const auto item = figure.itemOf(key);
  return item && !figure.items()[*item].sets.empty() ? figure.items()[*item].sets.front() : SIZE_MAX;
}
}  // namespace

TEST(DazWardrobe, AFiguresItemsHaveKeysAsTheOldAppGaveThem) {
  writeCharacter();
  AssetStore store(Library({library()}));
  const auto loaded =
      loadAsset(store, {.asset = "data/character.duf", .worn = {{.asset = "data/eyes.duf"}, {.asset = "data/hair.duf"}}});
  ASSERT_TRUE(loaded) << loaded.error();
  const auto& items = loaded->figure->items();
  ASSERT_EQ(items.size(), 3u);
  // each file "w<n>", its pieces past the first ".<k>"; each with the file it came from and its label
  EXPECT_EQ(items[0].key, "w1");
  EXPECT_EQ(items[0].label, "Test Eyes");
  EXPECT_EQ(items[0].asset, "data/eyes.duf");
  EXPECT_EQ(items[1].key, "w2");
  EXPECT_EQ(items[2].key, "w2.1");
  EXPECT_EQ(items[2].label, "Hair Fringe");
  EXPECT_EQ(items[2].asset, "data/hair.duf");
  EXPECT_EQ(items[2].sources, std::vector<std::string>{"data/hair/hair.dsf#Fringe"});
  // its share of the model: one vertex set, part and material each
  EXPECT_EQ(items[2].sets.size(), 1u);
  EXPECT_EQ(items[2].materials.size(), 1u);
  EXPECT_EQ(loaded->model.materials[items[2].materials[0]].name, "Hair");
  // each of its surfaces knows its key
  EXPECT_EQ(loaded->materials->base()[items[2].materials[0]].worn, "w2.1");

  // a scene file's keys kept; of a file whose pieces are all keyed, those alone (a cap taken off stays off)
  const auto keyed =
      loadAsset(store, {.asset = "data/character.duf",
                        .worn  = {{.asset = "data/hair.duf", .key = "w7.1"}, {.asset = "data/eyes.duf", .key = "w3"}}});
  ASSERT_TRUE(keyed) << keyed.error();
  ASSERT_EQ(keyed->figure->items().size(), 2u);
  EXPECT_EQ(keyed->figure->items()[0].key, "w7.1");
  EXPECT_EQ(keyed->figure->items()[0].label, "Hair Fringe");
  EXPECT_EQ(keyed->figure->items()[1].key, "w3");
  EXPECT_EQ(keyed->model.vertices.size(), 3u);  // the body, the fringe and the eyes: no cap
}

TEST(DazWardrobe, AnItemPutOnIsFittedAsALoadFitsIt) {
  writeCharacter();
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, {.asset = "data/character.duf", .worn = {{.asset = "data/eyes.duf"}}});
  ASSERT_TRUE(loaded) << loaded.error();
  const auto at  = std::chrono::steady_clock::now();
  const auto put = fv::daz::wearItems(store, wearerOf(*loaded), std::vector<std::string>{"data/shirt.duf"});
  ASSERT_TRUE(put) << put.error();
  std::printf("[ measure ] a shirt put on in %.1f ms\n",
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - at).count());
  EXPECT_EQ(put->put, std::vector<std::string>{"w2"});
  EXPECT_TRUE(put->takenOff.empty());
  const EditableFigure& figure = *put->figure;
  ASSERT_EQ(figure.items().size(), 2u);
  EXPECT_EQ(figure.items()[1].label, "Test Shirt");
  EXPECT_EQ(figure.items()[1].asset, "data/shirt.duf");

  // as a load with it on has it: its vertices fitted to her shape (its own copy of Long out a metre),
  // its material after hers, what she had shared
  const auto both =
      loadAsset(store, {.asset = "data/character.duf", .worn = {{.asset = "data/eyes.duf"}, {.asset = "data/shirt.duf"}}});
  ASSERT_TRUE(both) << both.error();
  ASSERT_EQ(put->model.vertices.size(), both->model.vertices.size());
  const size_t shirt = setOf(figure, "w2");
  ASSERT_LT(shirt, put->model.vertices.size());
  const auto& wanted = positionsOf(both->model, setOf(*both->figure, "w2"));
  const auto& got    = positionsOf(put->model, shirt);
  ASSERT_EQ(got.size(), wanted.size());
  for(size_t v = 0; v < got.size(); ++v)
    EXPECT_NEAR(glm::distance(got[v], wanted[v]), 0.0f, 1e-5f) << v;
  EXPECT_NEAR(got[0].x, 3.0f, 1e-5f);                                      // 200 cm, its copy of Long out a metre
  EXPECT_EQ(put->model.vertices.item(0), loaded->model.vertices.item(0));  // her body, untouched, shared
  ASSERT_EQ(put->model.materials.size(), loaded->model.materials.size() + 1);
  EXPECT_EQ(put->model.materials.back().name, "Cloth");
  ASSERT_EQ(put->materialWas.size(), put->model.materials.size());
  EXPECT_EQ(put->materialWas[0], std::optional<uint32_t>(0));
  EXPECT_FALSE(put->materialWas.back());
  EXPECT_EQ(put->materials->base().size(), put->model.materials.size());
  EXPECT_EQ(put->materials->base().back().worn, "w2");
  EXPECT_TRUE(put->model.firstProblem().empty());
  // posed as she is: a pose for every node, the shape at her values
  ASSERT_TRUE(put->pose);
  EXPECT_EQ(put->pose->size(), put->model.nodes.size());
  EXPECT_EQ(put->shape->values, loaded->shape->values);

  // a reshape of it moves the shirt with her as a load's does
  const auto shorter = figure.reshape(store, {.dials = {{"Long-0x1", 0.0f}}}, put->model, put->shape.get());
  EXPECT_NEAR(positionsOf(shorter.model, shirt)[0].x, 2.0f, 1e-5f);
}

TEST(DazWardrobe, AnItemTakenOffLeavesTheFigureAsItWasWithoutIt) {
  writeCharacter();
  AssetStore store(Library({library()}));
  const auto loaded =
      loadAsset(store, {.asset = "data/character.duf", .worn = {{.asset = "data/shirt.duf"}, {.asset = "data/eyes.duf"}}});
  ASSERT_TRUE(loaded) << loaded.error();
  const auto off = fv::daz::takeOffItems(wearerOf(*loaded), std::vector<std::string>{"w1"}, store);
  ASSERT_TRUE(off) << off.error();
  EXPECT_EQ(off->takenOff, std::vector<std::string>{"w1"});
  // its vertex set, part, material out; the eyes moved down a place, each still shared
  ASSERT_EQ(off->model.vertices.size(), loaded->model.vertices.size() - 1);
  EXPECT_EQ(off->model.vertices.item(0), loaded->model.vertices.item(0));
  EXPECT_EQ(off->model.vertices.item(1), loaded->model.vertices.item(2));
  ASSERT_EQ(off->model.materials.size(), loaded->model.materials.size() - 1);
  EXPECT_EQ(off->model.materials.back().name, "Eye Left");
  EXPECT_EQ(off->materialWas, (std::vector<std::optional<uint32_t>>{0u, 2u}));
  EXPECT_TRUE(off->model.firstProblem().empty());
  const EditableFigure& figure = *off->figure;
  ASSERT_EQ(figure.items().size(), 1u);
  EXPECT_EQ(figure.items()[0].key, "w2");
  EXPECT_EQ(figure.items()[0].sets, std::vector<uint32_t>{1});
  EXPECT_EQ(figure.parts().worn.size(), 1u);
  EXPECT_EQ(off->materials->base().size(), off->model.materials.size());
  EXPECT_FALSE(off->pose);  // nothing moved
  // a reshape of what is left keeps what didn't move
  const auto again = figure.reshape(store, loaded->shape->values, off->model, off->shape.get());
  EXPECT_EQ(again.model.vertices.item(1), off->model.vertices.item(1));
  // what it doesn't wear can't be taken off
  EXPECT_FALSE(fv::daz::takeOffItems(wearerOf(*loaded), std::vector<std::string>{"w9"}, store));
}

TEST(DazWardrobe, TheSameGarmentAgainTakesTheOneWornOff) {
  writeCharacter();
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, {.asset = "data/character.duf", .worn = {{.asset = "data/shirt.duf"}}});
  ASSERT_TRUE(loaded) << loaded.error();
  const auto red = fv::daz::wearItems(store, wearerOf(*loaded), std::vector<std::string>{"data/Shirt Red.duf"});
  ASSERT_TRUE(red) << red.error();
  EXPECT_EQ(red->takenOff, std::vector<std::string>{"w1"});
  EXPECT_EQ(red->put, std::vector<std::string>{"w2"});
  ASSERT_EQ(red->figure->items().size(), 1u);
  EXPECT_EQ(red->figure->items()[0].label, "Red Shirt");
  EXPECT_EQ(red->model.vertices.size(), 2u);
  EXPECT_EQ(red->model.materials.size(), 2u);
  EXPECT_FALSE(red->materialWas[1]);
  // another garment stays on
  const auto hair = fv::daz::wearItems(store, wearerOf(*loaded), std::vector<std::string>{"data/hair.duf"});
  ASSERT_TRUE(hair) << hair.error();
  EXPECT_TRUE(hair->takenOff.empty());
  EXPECT_EQ(hair->put, (std::vector<std::string>{"w2", "w2.1"}));
}

TEST(DazWardrobe, AnItemsOwnDialsAreListedAndMoveIt) {
  writeCharacter();
  AssetStore store(Library({library()}));
  const auto loaded =
      loadAsset(store, {.asset = "data/character.duf", .worn = {{.asset = "data/shirt.duf"}, {.asset = "data/hair.duf"}}});
  ASSERT_TRUE(loaded) << loaded.error();
  const EditableFigure& figure = *loaded->figure;
  // the shirt's Loosen Neck and the fringe's style: not its copy of her Long, nor its corrective
  std::vector<std::string> names;
  for(const EditableFigure::ItemDial& dial : figure.itemDials())
    names.push_back(dial.name);
  EXPECT_EQ(names, (std::vector<std::string>{"body_bs_LoosenNeck@w1", "Style@w2.1"}));
  EXPECT_EQ(figure.itemDials()[0].label, "Loosen Neck");
  EXPECT_EQ(figure.itemDials()[0].item, 0u);
  EXPECT_EQ(figure.itemDials()[1].loaded, 0.5f);  // as its file stands it
  EXPECT_EQ(figure.loadedValue("Style@w2.1"), 0.5f);
  EXPECT_EQ(figure.nameOf("style@W2.1"), "Style@w2.1");
  // a file from before keys names one by the key it had then: the one item with it is meant
  EXPECT_EQ(figure.nameOf("Style@w5"), "Style@w2.1");
  fv::daz::DialValues values{{"Style@w9", 1.0f}, {"Frown@w1", 1.0f}};
  EXPECT_EQ(figure.named(values), std::vector<std::string>{"Frown@w1"});
  EXPECT_EQ(values, (fv::daz::DialValues{{"Frown@w1", 1.0f}, {"Style@w2.1", 1.0f}}));

  // the fringe stands as its file has it; set, the shirt's neck loosens: 5 cm up, nothing else moved
  const size_t shirt = setOf(figure, "w1"), fringe = setOf(figure, "w2.1");
  EXPECT_NEAR(positionsOf(loaded->model, fringe)[0].z, 0.02f, 1e-6f);  // 4 cm at 0.5
  fv::daz::ShapeValues loose           = loaded->shape->values;
  loose.dials["body_bs_LoosenNeck@w1"] = 1.0f;
  const auto shaped                    = figure.reshape(store, loose, loaded->model, loaded->shape.get());
  EXPECT_NEAR(positionsOf(shaped.model, shirt)[1].y - positionsOf(loaded->model, shirt)[1].y, 0.05f, 1e-6f);
  EXPECT_EQ(positionsOf(shaped.model, shirt)[0], positionsOf(loaded->model, shirt)[0]);
  EXPECT_EQ(shaped.model.vertices.item(fringe), loaded->model.vertices.item(fringe));
  // the fringe's style off: back to its rest
  fv::daz::ShapeValues straight = loaded->shape->values;
  straight.dials["Style@w2.1"]  = 0.0f;
  EXPECT_NEAR(positionsOf(figure.reshape(store, straight, loaded->model, loaded->shape.get()).model, fringe)[0].z, 0.0f, 1e-6f);
  // taken off, its dials go with it
  const auto off = fv::daz::takeOffItems(wearerOf(*loaded), std::vector<std::string>{"w1"}, store);
  ASSERT_TRUE(off) << off.error();
  ASSERT_EQ(off->figure->itemDials().size(), 1u);
  EXPECT_EQ(off->figure->itemDials()[0].name, "Style@w2.1");
}

TEST(DazWardrobe, AnAnimationsDialsOfWhatTheFigureWearsAreTheItemsOwn) {
  writeCharacter();
  // the fringe's style by the figure's own url, the shirt's neck by its node's label, and a dial of
  // something it doesn't wear
  write("data/Sway.duf", R"({"asset_info": {"type": "preset_pose"}, "scene": {"animations": [
    {"url": "name://@selection#Style:?value", "keys": [[0, 0], [1, 1]]},
    {"url": "name://Test Shirt#body_bs_LoosenNeck:?value", "keys": [[0, 0], [1, 0.5]]},
    {"url": "name://Scarf#Flutter:?value", "keys": [[0, 1]]}]}})");
  AssetStore store(Library({library()}));
  const auto loaded =
      loadAsset(store, {.asset = "data/character.duf", .worn = {{.asset = "data/shirt.duf"}, {.asset = "data/hair.duf"}}});
  ASSERT_TRUE(loaded) << loaded.error();
  const auto read = fv::daz::readPoseFile(store, "data/Sway.duf");
  ASSERT_TRUE(read) << read.error();
  EXPECT_EQ(read->unread, 0u);
  const fv::daz::FigureClip clip = fv::daz::clipOnFigure(store, *read, "data/Sway.duf", *loaded->figure);
  ASSERT_EQ(clip.dials.size(), 2u);
  EXPECT_EQ(clip.dials[0].first, "Style@w2.1");
  EXPECT_EQ(clip.dials[1].first, "body_bs_LoosenNeck@w1");
  EXPECT_FLOAT_EQ(clip.dialsAt(1.0f)[1].second, 0.5f);
  EXPECT_EQ(clip.skipped, 1u);  // the scarf's
  EXPECT_TRUE(clip.animated);
}

TEST(DazWardrobe, AnItemsColourIsAChoiceLaidOverItAsItCame) {
  writeCharacter();
  AssetStore store(Library({library()}));
  const auto loaded =
      loadAsset(store, {.asset = "data/character.duf", .worn = {{.asset = "data/shirt.duf", .color = "data/Shirt Blue.duf"}}});
  ASSERT_TRUE(loaded) << loaded.error();
  EXPECT_EQ(loaded->colors, (std::vector<std::pair<std::string, std::string>>{{"w1", "data/Shirt Blue.duf"}}));
  const auto cloth = std::ranges::find(loaded->model.materials, "Cloth", &fv::scene::Material::name);
  ASSERT_NE(cloth, loaded->model.materials.end());
  EXPECT_EQ(glm::vec3(cloth->baseColor), glm::vec3(0.0f, 0.0f, 1.0f));
  // made again without it, it is as it was worn; with it, blue again
  const size_t m = size_t(cloth - loaded->model.materials.begin());
  EXPECT_EQ(glm::vec3(fv::daz::restyle(store, *loaded->materials, {}, {}).materials.materials[m].baseColor), glm::vec3(1.0f));
  const auto blue = fv::daz::restyle(store, *loaded->materials, {.colors = {{"w1", "data/Shirt Blue.duf"}}}, {});
  EXPECT_EQ(glm::vec3(blue.materials.materials[m].baseColor), glm::vec3(0.0f, 0.0f, 1.0f));
  EXPECT_EQ(blue.materials.surfaces[m].preset, "data/Shirt Blue.duf");
  EXPECT_TRUE(blue.notes.empty());
}

// The real library: an outfit put on Genesis 9 as a scene file has her, fitted, and how long it takes
// (FV_DAZ_LIBRARY names it)
TEST(DazWardrobe, RealLibraryPutsOnAndTakesOff) {
  const auto root = realLibrary();
  if(!root)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content library";
  AssetStore        store(Library({*root}));
  const std::string figure = "People/Genesis 9/Genesis 9.duf";
  const std::string hair   = "People/Genesis 9/Hair/DAZ 3D/Megan Straight Hair/Megan Straight Hair.duf";
  if(!store.library().find(figure) || !store.library().find(hair))
    GTEST_SKIP() << "Genesis 9 or its hair isn't in the library";
  const auto loaded = loadAsset(store, {.asset = figure}, {.subdivision = 1});
  ASSERT_TRUE(loaded) << loaded.error();
  const auto at  = std::chrono::steady_clock::now();
  const auto put = fv::daz::wearItems(store, wearerOf(*loaded, figure), std::vector<std::string>{hair});
  ASSERT_TRUE(put) << put.error();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - at).count();
  std::printf(
      "[ measure ] %s put on Genesis 9 in %.0f ms (%zu vertex sets, %zu materials): read %.0f, drawn %.0f, merged %.0f, "
      "fitted %.0f ms\n",
      hair.c_str(), ms, put->model.vertices.size(), put->model.materials.size(), put->steps.read, put->steps.drawn,
      put->steps.merged, put->steps.fitted);
  EXPECT_FALSE(put->put.empty());
  EXPECT_TRUE(put->model.firstProblem().empty());
  EXPECT_EQ(put->model.vertices.item(0), loaded->model.vertices.item(0));  // her body as it was
  const auto off = fv::daz::takeOffItems(wearerOf(*loaded, figure), std::vector<std::string>{}, store);
  EXPECT_FALSE(off);
  Wearer     dressed{.figure    = put->figure,
                     .model     = std::make_shared<const fv::scene::Model>(put->model),
                     .shape     = put->shape,
                     .materials = put->materials,
                     .values    = put->shape->values,
                     .asset     = figure};
  const auto from  = std::chrono::steady_clock::now();
  const auto taken = fv::daz::takeOffItems(dressed, put->put, store);
  ASSERT_TRUE(taken) << taken.error();
  std::printf("[ measure ] taken off in %.0f ms\n",
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count());
  EXPECT_EQ(taken->model.vertices.size(), loaded->model.vertices.size());
  EXPECT_EQ(taken->model.materials.size(), loaded->model.materials.size());
}

TEST(DazWardrobe, WhatIsPutOnTakesNoKeyOrNumberItsSceneFileStillHolds) {
  writeCharacter();
  AssetStore store(Library({library()}));
  const auto loaded =
      loadAsset(store, {.asset = "data/character.duf", .worn = {{.asset = "data/eyes.duf", .key = "w1", .id = 3}}});
  ASSERT_TRUE(loaded) << loaded.error();
  // the file's w2 (number 9) couldn't be put on here: the shirt is w3, numbered past it
  Wearer wearer    = wearerOf(*loaded);
  wearer.takenKeys = {"w2"};
  wearer.lastId    = 9;
  const auto put   = fv::daz::wearItems(store, wearer, std::vector<std::string>{"data/shirt.duf"});
  ASSERT_TRUE(put) << put.error();
  EXPECT_EQ(put->put, std::vector<std::string>{"w3"});
  EXPECT_EQ(put->figure->items().back().id, 10);
}

TEST(DazWardrobe, AnItemTakenOffTakesTheImagesOnlyItReadWithIt) {
  writeCharacter();
  AssetStore store(Library({library()}));
  const auto loaded =
      loadAsset(store, {.asset = "data/character.duf", .worn = {{.asset = "data/shirt.duf"}, {.asset = "data/eyes.duf"}}});
  ASSERT_TRUE(loaded) << loaded.error();
  // the shirt reads an image of its own and one the eyes read too; a third no material reads
  fv::scene::Model model = loaded->model;
  const auto       image = [](uint32_t side) {
    return std::make_shared<const fv::scene::Image>(fv::scene::Image{.width = side, .height = side});
  };
  model.images     = {image(1), image(2), image(3)};
  const auto named = [&](std::string_view name) {
    return size_t(std::ranges::find(model.materials, name, &fv::scene::Material::name) - model.materials.begin());
  };
  const size_t cloth = named("Cloth"), eye = named("Eye Left");
  ASSERT_LT(cloth, model.materials.size());
  ASSERT_LT(eye, model.materials.size());
  model.materials[cloth].baseColorTexture.image = 0;
  model.materials[cloth].normalTexture.image    = 1;
  model.materials[eye].baseColorTexture.image   = 1;
  Wearer wearer                                 = wearerOf(*loaded);
  wearer.model                                  = std::make_shared<const fv::scene::Model>(model);
  const auto off                                = fv::daz::takeOffItems(wearer, std::vector<std::string>{"w1"}, store);
  ASSERT_TRUE(off) << off.error();
  // the eyes' image alone, theirs now the first
  ASSERT_EQ(off->model.images.size(), 1u);
  EXPECT_EQ(off->model.images[0], model.images[1]);
  const auto left = std::ranges::find(off->model.materials, "Eye Left", &fv::scene::Material::name);
  ASSERT_NE(left, off->model.materials.end());
  EXPECT_EQ(left->baseColorTexture.image, std::optional<uint32_t>(0));
  EXPECT_TRUE(off->model.firstProblem().empty());
}

TEST(DazWardrobe, AnItemPutOnHasItsImagesAtTheSizeTheFiguresWereReadAt) {
  writeCharacter();
  // a shirt printed with a 32-pixel image
  fv::io::Rgb8Image print{.width = 32, .height = 32};
  print.pixels.assign(size_t(32) * 32 * 3, 200);
  const auto encoded = fv::io::encodeImage(print, fv::io::ImageFileFormat::Png);
  ASSERT_TRUE(encoded.ok()) << encoded.error;
  std::filesystem::create_directories(library() / "Runtime/Textures");
  ASSERT_TRUE(fv::io::writeImageFile(library() / "Runtime/Textures/print.png", encoded.bytes).empty());
  write("data/printed shirt.duf", R"({"scene": {"nodes": [
    {"id": "Shirt", "label": "Printed Shirt", "url": "/data/shirt/shirt.dsf#Shirt", "geometries": [{"id": "Shirt-1", "url": "/data/shirt/shirt.dsf#shirt"}]}],
    "materials": [{"id": "Cloth", "geometry": "#Shirt-1", "groups": ["Cloth"],
      "diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color", "value": [1, 1, 1], "image_file": "/Runtime/Textures/print.png"}}}]}})");
  AssetStore store(Library({library()}));
  // the figure read at 8 pixels or at the default: what it puts on is read at its size, whatever the
  // wear's options say
  for(const uint32_t size : {8u, 2048u}) {
    const auto loaded = loadAsset(store, {.asset = "data/character.duf"}, {.maxTextureSize = size});
    ASSERT_TRUE(loaded) << loaded.error();
    EXPECT_EQ(loaded->materials->maxTextureSize(), size);
    const auto put = fv::daz::wearItems(store, wearerOf(*loaded), std::vector<std::string>{"data/printed shirt.duf"},
                                        {.maxTextureSize = 16});
    ASSERT_TRUE(put) << put.error();
    ASSERT_EQ(put->model.images.size(), 1u);
    EXPECT_EQ(put->model.images[0]->width, std::min(size, 32u));
    EXPECT_EQ(put->materials->maxTextureSize(), size);
  }
}

TEST(DazWardrobe, AnItemsOwnBonesPoseGoesWithIt) {
  writeCharacter();
  // a skirt with a bone of its own, which a scene's pose turns
  write("data/skirt/skirt.dsf", R"({"geometry_library": [{"id": "skirt", "type": "polygon_mesh",
      "vertices": {"count": 3, "values": [[0, 1, 0], [50, 1, 0], [0, 1, 50]]},
      "polygon_material_groups": {"count": 1, "values": ["Skirt"]}, "polylist": {"count": 1, "values": [[0, 0, 0, 1, 2]]}}],
    "node_library": [{"id": "Skirt", "type": "figure"},
      {"id": "skirt_front", "type": "bone", "parent": "#Skirt", "center_point": [{"id": "y", "value": 1}]}],
    "modifier_library": [{"id": "SkinBinding", "skin": {"geometry": "#skirt", "joints": [
      {"id": "skirt_front", "node": "#skirt_front", "node_weights": {"values": [[0, 1], [1, 1], [2, 1]]}}]}}]})");
  write("data/skirt.duf", R"({"scene": {"nodes": [
    {"id": "Skirt", "label": "Test Skirt", "url": "/data/skirt/skirt.dsf#Skirt", "geometries": [{"id": "Skirt-1", "url": "/data/skirt/skirt.dsf#skirt"}]}],
    "modifiers": [{"id": "SkinBinding", "url": "/data/skirt/skirt.dsf#SkinBinding"}]}})");
  AssetStore store(Library({library()}));
  const auto loaded =
      loadAsset(store, {.asset = "data/character.duf",
                        .worn  = {{.asset = "data/skirt.duf"}, {.asset = "data/shirt.duf"}},
                        .pose = {{.bone = "skirt_front", .axis = 0, .value = 30.0f}, {.bone = "arm", .axis = 0, .value = 10.0f}}});
  ASSERT_TRUE(loaded) << loaded.error();
  ASSERT_TRUE(loaded->figure->rig().find("skirt_front"));
  // taken off, its bone's turn goes with it; the figure's own stays
  const Wearer wearer = wearerOf(*loaded);
  const auto   off    = fv::daz::takeOffItems(wearer, std::vector<std::string>{"w1"}, store);
  ASSERT_TRUE(off) << off.error();
  EXPECT_TRUE(std::ranges::contains(off->bonesGone, "skirt_front"));
  ASSERT_EQ(off->shape->values.pose.size(), 1u);
  EXPECT_EQ(off->shape->values.pose[0].bone, "arm");
  // the shirt taken off instead: the skirt's bone isn't the shirt's
  const auto shirt = fv::daz::takeOffItems(wearer, std::vector<std::string>{"w2"}, store);
  ASSERT_TRUE(shirt) << shirt.error();
  EXPECT_TRUE(shirt->bonesGone.empty());
}

TEST(DazWardrobe, AnItemsOwnJointCorrectiveFollowsTheBonesThatDriveIt) {
  writeCharacter();
  // the shirt's own corrective of the arm's bend: a hidden morph the figure has no dial for, its file's
  // formula reading the arm's turn (a quarter turn is all of it)
  write("data/shirt/Morphs/Test/pJCMShirtArmBend.dsf", R"({"modifier_library": [
    {"id": "pJCMShirtArmBend", "name": "pJCMShirtArmBend", "parent": "#Shirt", "channel": {"id": "value", "value": 0, "min": 0, "max": 1},
     "formulas": [{"output": "Shirt:#pJCMShirtArmBend?value", "operations": [
       {"op": "push", "url": "arm:#arm?rotation/x"}, {"op": "push", "val": 0.0111111}, {"op": "mult"}]}],
     "morph": {"vertex_count": 3, "deltas": {"values": [[1, 0, 10, 0]]}}}]})");
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, {.asset = "data/character.duf", .worn = {{.asset = "data/shirt.duf"}}});
  ASSERT_TRUE(loaded) << loaded.error();
  const EditableFigure& figure = *loaded->figure;
  const size_t          shirt  = setOf(figure, "w1");
  // not a dial of its own to list
  EXPECT_TRUE(std::ranges::none_of(figure.itemDials(), [](const auto& dial) { return dial.name.starts_with("pJCM"); }));
  // the arm bent a quarter: the sleeve's middle 10 cm up; straight again, back
  fv::daz::ShapeValues bent = loaded->shape->values;
  bent.pose.push_back({.bone = "arm", .axis = 0, .value = 90.0f});
  const auto shaped = figure.reshape(store, bent, loaded->model, loaded->shape.get());
  EXPECT_NEAR(positionsOf(shaped.model, shirt)[1].y - positionsOf(loaded->model, shirt)[1].y, 0.1f, 1e-4f);
  EXPECT_EQ(positionsOf(shaped.model, shirt)[0], positionsOf(loaded->model, shirt)[0]);
  const auto straight = figure.reshape(store, loaded->shape->values, shaped.model, shaped.shape.get());
  EXPECT_NEAR(positionsOf(straight.model, shirt)[1].y, positionsOf(loaded->model, shirt)[1].y, 1e-6f);
}

TEST(DazWardrobe, AHeelPosesTheFeetAndPutsThemBackAsItComesOff) {
  writeCharacter();
  // the figure's foot dial, and a heel whose file sets it (as a Genesis 9 heel sets its own)
  write("data/rig/Morphs/Test/Feet/body_ctrl_lFootHeeledShoe.dsf", R"({"modifier_library": [
    {"id": "body_ctrl_lFootHeeledShoe", "name": "body_ctrl_lFootHeeledShoe", "parent": "#Figure",
     "channel": {"id": "value", "value": 0, "min": 0, "max": 1}}]})");
  write("data/heel.duf", R"({"scene": {"nodes": [
    {"id": "Shirt", "label": "Test Heel", "url": "/data/shirt/shirt.dsf#Shirt", "geometries": [{"id": "Shirt-1", "url": "/data/shirt/shirt.dsf#shirt"}]}],
    "animations": [{"url": "name://@selection#body_ctrl_lFootHeeledShoe:?value", "keys": [[0, 0.8]]}]}})");
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, {.asset = "data/character.duf"});
  ASSERT_TRUE(loaded) << loaded.error();
  const auto put = fv::daz::wearItems(store, wearerOf(*loaded), std::vector<std::string>{"data/heel.duf"});
  ASSERT_TRUE(put) << put.error();
  // the feet set, fitted with them set, and kept by the heel to put back
  ASSERT_EQ(put->feet.size(), 1u);
  const std::string dial = put->feet[0].dial;
  EXPECT_EQ(dial, "body_ctrl_lFootHeeledShoe");
  EXPECT_EQ(put->feet[0].value, 0.8f);
  EXPECT_EQ(put->shape->values.dials.at(dial), 0.8f);
  ASSERT_EQ(put->figure->items().size(), 1u);
  ASSERT_EQ(put->figure->items()[0].feet.size(), 1u);
  EXPECT_FALSE(put->figure->items()[0].feet[0].before);
  fv::daz::ShapeValues values = loaded->shape->values;
  fv::daz::putFeet(values, put->feet);
  EXPECT_EQ(values.dials.at(dial), 0.8f);

  // taken off, the feet go back as they were
  const Wearer dressed{.figure    = put->figure,
                       .model     = std::make_shared<const fv::scene::Model>(put->model),
                       .shape     = put->shape,
                       .materials = put->materials,
                       .values    = values,
                       .asset     = "data/character.duf"};
  const auto   off = fv::daz::takeOffItems(dressed, put->put, store);
  ASSERT_TRUE(off) << off.error();
  fv::daz::ShapeValues back = values;
  fv::daz::putFeet(back, off->feet);
  EXPECT_FALSE(back.dials.contains(dial));
  // unless they were moved since: then they are the user's
  fv::daz::ShapeValues moved = values;
  moved.dials[dial]          = 0.3f;
  fv::daz::putFeet(moved, off->feet);
  EXPECT_EQ(moved.dials.at(dial), 0.3f);
  // a garment that sets nothing of the feet leaves them
  const auto shirt = fv::daz::wearItems(store, wearerOf(*loaded), std::vector<std::string>{"data/shirt.duf"});
  ASSERT_TRUE(shirt) << shirt.error();
  EXPECT_TRUE(shirt->feet.empty());
}

TEST(DazWardrobe, AColourIsTheItemsOverThePresetsAndOnlyAPresetThatLandsOnItIsOne) {
  writeCharacter();
  write("data/Cloth Green.duf",
        R"({"scene": {"animations": [{"url": "name://@selection#materials/Cloth:?diffuse/value", "keys": [[0, [0, 1, 0]]]}]}})");
  AssetStore store(Library({library()}));
  const auto loaded =
      loadAsset(store, {.asset = "data/character.duf", .worn = {{.asset = "data/shirt.duf"}, {.asset = "data/eyes.duf"}}});
  ASSERT_TRUE(loaded) << loaded.error();
  const auto cloth =
      size_t(std::ranges::find(loaded->model.materials, "Cloth", &fv::scene::Material::name) - loaded->model.materials.begin());
  ASSERT_LT(cloth, loaded->model.materials.size());
  // a figure preset reaching the shirt, and the shirt's colour: the colour, laid after it (the old app's order)
  const auto both = fv::daz::restyle(store, *loaded->materials,
                                     {.presets = {"data/Cloth Green.duf"}, .colors = {{"w1", "data/Shirt Blue.duf"}}}, {});
  EXPECT_EQ(glm::vec3(both.materials.materials[cloth].baseColor), glm::vec3(0.0f, 0.0f, 1.0f));
  // its own colour chosen: as it came, the preset off it
  const auto own =
      fv::daz::restyle(store, *loaded->materials, {.presets = {"data/Cloth Green.duf"}, .colors = {{"w1", ""}}}, {});
  EXPECT_EQ(glm::vec3(own.materials.materials[cloth].baseColor), glm::vec3(1.0f));
  // which presets are a colour of the shirt, and of the eyes
  const std::vector<std::string> files = {"data/Shirt Blue.duf", "data/Cloth Green.duf", "data/nothing.duf"};
  EXPECT_EQ(fv::daz::presetsOnItems(store, *loaded->materials, std::vector<std::string>{"w1"}, files),
            (std::vector<uint8_t>{1, 1, 0}));
  EXPECT_EQ(fv::daz::presetsOnItems(store, *loaded->materials, std::vector<std::string>{"w2"}, files),
            (std::vector<uint8_t>{0, 0, 0}));
}

TEST(DazWardrobe, A3DelightItemTakesTheIrayMaterialThatKeepsItsLook) {
  writeCharacter();
  // an Iray Uber definition, and presets of it for the shirt's Cloth: whole (kWholeMaterial values), one
  // of them with another print; and a few values alone (a colour)
  write("data/iray.dsf", R"({"material_library": [{"id": "Uber_Iray",
      "extra": [{"type": "studio/material/uber_iray"}, {"type": "studio_material_channels", "channels": [
        {"channel": {"id": "Glossy Layered Weight", "value": 1}}]}]}]})");
  const auto whole = [](const std::string& extra) {
    std::string animations;
    for(size_t i = 0; i < fv::daz::kWholeMaterial; ++i)
      animations += std::format(R"({{"url": "name://@selection#materials/Cloth:?extra/studio_material_channels/channels/Value%20{}/value", "keys": [[0, 1]]}},)",
                                i);
    animations += extra;
    return std::format(R"({{"scene": {{"materials": [{{"url": "/data/iray.dsf#Uber_Iray", "groups": ["Cloth"],
      "extra": [{{"type": "studio/material/uber_iray"}}]}}], "animations": [{}]}}}})",
                       animations);
  };
  write("data/Shirt Iray.duf", whole(R"({"url": "name://@selection#materials/Cloth:?diffuse/value", "keys": [[0, [1, 1, 1]]]})"));
  // the shirt as a 3Delight-era product has it
  write("data/old shirt.duf", R"({"scene": {"nodes": [
    {"id": "Shirt", "label": "Old Shirt", "url": "/data/shirt/shirt.dsf#Shirt", "geometries": [{"id": "Shirt-1", "url": "/data/shirt/shirt.dsf#shirt"}]}],
    "materials": [{"id": "Cloth", "geometry": "#Shirt-1", "groups": ["Cloth"], "extra": [{"type": "studio/material/daz_shader"}],
      "diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color", "value": [1, 1, 1]}}}]}})");
  write("data/Shirt Iray Print.duf",
        whole(R"({"url": "name://@selection#materials/Cloth:?diffuse/image_file", "keys": [[0, "/Runtime/Textures/print.png"]]})"));
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, {.asset = "data/character.duf", .worn = {{.asset = "data/old shirt.duf"}}});
  ASSERT_TRUE(loaded) << loaded.error();
  const std::vector<std::string> shirt = {"w1"};
  // the whole Iray one of its own look; not a colour alone, nor another print
  EXPECT_EQ(fv::daz::chooseIrayPreset(store, *loaded->materials, shirt,
                                      std::vector<std::string>{"data/Shirt Blue.duf", "data/Shirt Iray Print.duf", "data/Shirt Iray.duf"}),
            "data/Shirt Iray.duf");
  EXPECT_FALSE(fv::daz::chooseIrayPreset(store, *loaded->materials, shirt,
                                         std::vector<std::string>{"data/Shirt Blue.duf", "data/Shirt Iray Print.duf"}));
  // what it doesn't wear takes none
  EXPECT_FALSE(fv::daz::chooseIrayPreset(store, *loaded->materials, std::vector<std::string>{"w9"},
                                         std::vector<std::string>{"data/Shirt Iray.duf"}));
}
