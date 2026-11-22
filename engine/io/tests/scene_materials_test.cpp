#include "engine/io/scene_file.hpp"

#include <gtest/gtest.h>
#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party

#include <fstream>

using fv::io::readSceneFile;
using fv::scene::EditValue;
namespace edit = fv::scene::edit;
using Json     = nlohmann::ordered_json;

namespace {
std::filesystem::path writeFile(const std::string& name, const std::string& text) {
  const std::filesystem::path folder = std::filesystem::path(testing::TempDir()) / "fv_scene_materials";
  std::filesystem::create_directories(folder);
  std::ofstream(folder / name, std::ios::binary) << text;
  return folder / name;
}

Json jsonOf(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return Json::parse(in);
}

// A figure and a model as the old app wrote them: its edits by material, an edit of a newer app's, a map
// swapped, the presets it chose, its tattoos and a shader on a surface
constexpr char kOldScene[] = R"({"version": 3, "app": "Figure Viewer", "props": [
  {"id": "p:1", "kind": "character", "name": "Leyla", "parent": null, "visible": true,
   "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "e": [0, 0, 0], "s": [1, 1, 1]},
   "source": {"path": null, "rel": "People/Genesis 9/Characters/Leyla 9.duf", "format": "duf"},
   "figure": {"worn": [], "morphs": {}, "pose": [],
              "materials": {"Body": {"edits": {"color": "#c08a62", "roughness": 0.45, "metal": "gold", "sparkle": 3}},
                            "Lips": {"edits": {"makeupColor": "#c0596b", "makeupWeight": 0.7}},
                            "Shirt#1": {"edits": {"baseMap": "/Runtime/Textures/FigureViewer/User/0123/print.png",
                                                  "uvScaleU": 2, "doubleSided": true, "alphaMode": "hash"}}},
              "materialPresets": ["People/Genesis 9/Materials/Glossy Lips.duf"],
              "materialPresetsOver": ["People/Genesis 9/Materials/Red Nails.duf"],
              "skin": "People/Genesis 9/Characters/Leyla Skin.duf", "eyes": null,
              "tattoos": [{"rel": "People/Tattoos/Rose.duf", "on": false, "opacity": 0.5}],
              "shaders": {"Shirt": {"rel": "Shader Presets/Iray/DAZ Uber/Metal/Gold.duf", "options": []}}}},
  {"id": "p:2", "kind": "model", "name": "chair", "parent": null, "visible": true,
   "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "e": [0, 0, 0], "s": [1, 1, 1]},
   "source": {"path": "chair.glb", "rel": null, "format": "glb"},
   "model": {"materials": {"Material-0": {"edits": {"sheenColor": "#cccccc", "clearcoat": 0.8, "emissiveIntensity": 4}}}}}]})";

fv::io::SceneSave saveOf(const fv::io::SceneFile& file) {
  return {.original = file.json, .props = file.props};
}
}  // namespace

TEST(SceneMaterials, EveryEditAndChoiceTheOldAppWroteIsRead) {
  const auto file = readSceneFile(writeFile("old.fvscene", kOldScene));
  ASSERT_TRUE(file.ok()) << file.error;
  ASSERT_EQ(file.props.size(), 2u);
  const fv::io::SceneProp& figure = file.props[0];
  ASSERT_EQ(figure.materials.size(), 3u);
  const auto& [body, bodyEdits] = figure.materials[0];
  EXPECT_EQ(body, "Body");
  EXPECT_NEAR(glm::distance(*bodyEdits.color(edit::kColor), fv::scene::linearFromSrgb(0xc08a62)), 0.0f, 1e-6f);
  EXPECT_EQ(bodyEdits.number(edit::kRoughness), 0.45f);
  EXPECT_EQ(bodyEdits.text(edit::kMetal), "gold");
  EXPECT_FALSE(bodyEdits.has("sparkle"));  // a newer app's: kept in the file, not here
  const auto& shirt = figure.materials[2].second;
  EXPECT_EQ(shirt.text(edit::kBaseMap), "/Runtime/Textures/FigureViewer/User/0123/print.png");
  EXPECT_EQ(shirt.number(edit::kUvScaleU), 2.0f);
  EXPECT_EQ(shirt.flag(edit::kDoubleSided), true);
  EXPECT_EQ(shirt.text(edit::kAlphaMode), "hash");
  EXPECT_EQ(figure.materials[1].second.number(edit::kMakeupWeight), 0.7f);

  const fv::scene::MaterialChoices& chose = figure.choices;
  EXPECT_EQ(chose.presets, std::vector<std::string>{"People/Genesis 9/Materials/Glossy Lips.duf"});
  EXPECT_EQ(chose.presetsOver, std::vector<std::string>{"People/Genesis 9/Materials/Red Nails.duf"});
  EXPECT_EQ(chose.skin, "People/Genesis 9/Characters/Leyla Skin.duf");
  EXPECT_EQ(chose.eyes, "");   // the character's own, chosen
  EXPECT_FALSE(chose.makeup);  // never chosen
  ASSERT_EQ(chose.tattoos.size(), 1u);
  EXPECT_FALSE(chose.tattoos[0].on);
  EXPECT_FLOAT_EQ(chose.tattoos[0].opacity, 0.5f);
  ASSERT_EQ(chose.shaders.size(), 1u);
  EXPECT_EQ(chose.shaders[0].first, "Shirt");
  EXPECT_EQ(chose.shaders[0].second.rel, "Shader Presets/Iray/DAZ Uber/Metal/Gold.duf");

  const fv::io::SceneProp& chair = file.props[1];
  ASSERT_EQ(chair.materials.size(), 1u);
  EXPECT_EQ(chair.materials[0].second.number(edit::kClearcoat), 0.8f);
  EXPECT_EQ(chair.materials[0].second.number(edit::kEmissiveIntensity), 4.0f);
}

TEST(SceneMaterials, AFileWrittenAsItWasReadKeepsItsMaterialsAsTheyWere) {
  const std::filesystem::path original = writeFile("old.fvscene", kOldScene);
  const auto                  file     = readSceneFile(original);
  ASSERT_TRUE(file.ok()) << file.error;
  const std::filesystem::path again = writeFile("old again.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(again, saveOf(file)));
  EXPECT_EQ(jsonOf(again)["props"], jsonOf(original)["props"]);  // every key, in its order, with its value
}

TEST(SceneMaterials, ChangedEditsAndChoicesAreWrittenOverWhatTheAppDoesntKnowKept) {
  const auto file = readSceneFile(writeFile("old.fvscene", kOldScene));
  ASSERT_TRUE(file.ok()) << file.error;
  fv::io::SceneSave save = saveOf(file);
  auto&             body = save.props[0].materials[0].second;
  ASSERT_TRUE(body.set(edit::kRoughness, EditValue(0.2f)).empty());
  ASSERT_TRUE(body.set(edit::kMetal, std::nullopt).empty());
  ASSERT_TRUE(body.set(edit::kSheenColor, EditValue(glm::vec3(1.0f))).empty());
  save.props[0].materials.erase(save.props[0].materials.begin() + 1);  // the lips' edits all taken off
  fv::scene::MaterialEdits face;
  ASSERT_TRUE(face.set(edit::kSpecular, EditValue(0.3f)).empty());
  save.props[0].materials.emplace_back("Face", face);
  save.props[0].choices.eyes = "People/Genesis 9/Eyes/Hazel.duf";
  save.props[0].choices.tattoos.clear();
  save.props[1].materials.clear();
  const std::filesystem::path path = writeFile("old edited.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));

  const Json  after     = jsonOf(path);
  const Json& materials = after["props"][0]["figure"]["materials"];
  EXPECT_EQ(materials["Body"]["edits"]["roughness"], 0.2);
  EXPECT_FALSE(materials["Body"]["edits"].contains("metal"));
  EXPECT_EQ(materials["Body"]["edits"]["sheenColor"], "#ffffff");
  EXPECT_EQ(materials["Body"]["edits"]["sparkle"], 3);  // a newer app's, kept
  EXPECT_FALSE(materials.contains("Lips"));
  EXPECT_EQ(materials["Face"]["edits"]["specular"], 0.3);
  EXPECT_EQ(materials["Shirt#1"], Json::parse(kOldScene)["props"][0]["figure"]["materials"]["Shirt#1"]);
  EXPECT_EQ(after["props"][0]["figure"]["eyes"], "People/Genesis 9/Eyes/Hazel.duf");
  EXPECT_EQ(after["props"][0]["figure"]["skin"], "People/Genesis 9/Characters/Leyla Skin.duf");
  EXPECT_FALSE(after["props"][0]["figure"].contains("tattoos"));
  EXPECT_EQ(after["props"][0]["figure"]["worn"], Json::array());  // the rest of the figure as it was
  EXPECT_EQ(after["props"][1]["model"]["materials"], Json::object());

  // and read back as they were saved
  const auto again = readSceneFile(path);
  ASSERT_TRUE(again.ok()) << again.error;
  EXPECT_EQ(again.props[0].choices, save.props[0].choices);
  ASSERT_EQ(again.props[0].materials.size(), 3u);
  EXPECT_EQ(again.props[0].materials[0].second.number(edit::kRoughness), 0.2f);
  EXPECT_EQ(again.props[0].materials[2].first, "Face");
}

TEST(SceneMaterials, ANewPropsRecordHoldsItsEditsAndChoices) {
  fv::io::SceneProp figure{.id = "p:1", .kind = fv::io::SceneProp::Kind::Daz, .kindName = "character", .name = "Leyla"};
  figure.asset = "People/Genesis 9/Characters/Leyla 9.duf";
  ASSERT_TRUE(
      figure.materials.emplace_back("Body", fv::scene::MaterialEdits{}).second.set(edit::kRoughness, EditValue(0.3f)).empty());
  figure.choices.eyes = "People/Genesis 9/Eyes/Hazel.duf";
  fv::io::SceneProp model{.id = "p:2", .kind = fv::io::SceneProp::Kind::Model, .kindName = "model", .name = "chair"};
  ASSERT_TRUE(model.materials.emplace_back("Material-0", fv::scene::MaterialEdits{})
                  .second.set(edit::kColor, EditValue(glm::vec3(1, 0, 0)))
                  .empty());
  const std::filesystem::path path = writeFile("new.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, {.props = {figure, model}}));
  const Json after = jsonOf(path);
  EXPECT_EQ(after["props"][0]["figure"]["materials"]["Body"]["edits"]["roughness"], 0.3);
  EXPECT_EQ(after["props"][0]["figure"]["eyes"], "People/Genesis 9/Eyes/Hazel.duf");
  EXPECT_EQ(after["props"][0]["figure"]["materialPresets"], Json::array());
  EXPECT_EQ(after["props"][1]["model"]["materials"]["Material-0"]["edits"]["color"], "#ff0000");
  const auto again = readSceneFile(path);
  ASSERT_TRUE(again.ok()) << again.error;
  EXPECT_EQ(again.props[0].materials, figure.materials);
  EXPECT_EQ(again.props[0].choices, figure.choices);
  EXPECT_EQ(again.props[1].materials, model.materials);
}

TEST(SceneMaterials, AWornItemsColourRewritesNoneOfTheChoicesAndAChangedOneKeepsWhatItDoesntRead) {
  // a tattoo and a shader with fields of a newer app's
  Json scene                                            = Json::parse(kOldScene);
  scene["props"][0]["figure"]["tattoos"][0]["blend"]    = "multiply";
  scene["props"][0]["figure"]["shaders"]["Shirt"]["by"] = "newer app";
  const std::filesystem::path original                  = writeFile("coloured.fvscene", scene.dump());
  const auto                  file                      = readSceneFile(original);
  ASSERT_TRUE(file.ok()) << file.error;
  // a worn item's colour is its worn entry's: the choices as they were read are written as they were
  fv::io::SceneSave save = saveOf(file);
  save.props[0].choices.colors.emplace_back("w1", "People/Clothing/Shirt Blue.duf");
  ASSERT_TRUE(fv::io::writeSceneFile(original, save));
  EXPECT_EQ(jsonOf(original)["props"], scene["props"]);
  // the tattoo shown now: its entry over the one it had, its blend kept; the shader's kept too
  save.props[0].choices.tattoos[0].on = true;
  ASSERT_TRUE(fv::io::writeSceneFile(original, save));
  const Json figure = jsonOf(original)["props"][0]["figure"];
  EXPECT_EQ(figure["tattoos"][0]["on"], true);
  EXPECT_EQ(figure["tattoos"][0]["blend"], "multiply");
  EXPECT_EQ(figure["shaders"]["Shirt"]["by"], "newer app");
  EXPECT_FALSE(figure.contains("colors"));
}
