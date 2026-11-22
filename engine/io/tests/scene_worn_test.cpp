// What a DAZ figure wears in a scene file: every item the old app wrote read, shown or hidden, with its
// key, number and colour; written back over the entries it was read from, what this app doesn't read of
// them kept, both ways
#include "engine/io/scene_file.hpp"

#include <gtest/gtest.h>
#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party

#include <fstream>

using fv::io::readSceneFile;
using fv::io::SceneProp;
using Json = nlohmann::ordered_json;

namespace {
// A file of the test's own: tests run beside each other write apart
std::filesystem::path writeFile(const std::string& name, const std::string& text) {
  const std::filesystem::path folder = std::filesystem::path(testing::TempDir()) / "fv_scene_worn"
                                       / testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::create_directories(folder);
  std::ofstream(folder / name, std::ios::binary) << text;
  return folder / name;
}

Json jsonOf(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return Json::parse(in);
}

// A figure as the old app wrote it: a hair of two pieces with keys and numbers, its colour chosen and
// draped by dForce; a shirt hidden, made skin tight; boots of an old file (no key, no number) in their
// own colour; and an entry that names no file
constexpr char kOldScene[] = R"({"version": 3, "app": "Figure Viewer", "props": [
  {"id": "p:1", "kind": "character", "name": "Leyla", "parent": null, "visible": true,
   "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "e": [0, 0, 0], "s": [1, 1, 1]},
   "source": {"path": null, "rel": "People/Genesis 9/Characters/Leyla 9.duf", "format": "duf"},
   "figure": {"worn": [
       {"rel": "People/Genesis 9/Hair/Lena/Lena.duf", "visible": true, "label": "Lena Cap", "id": 4, "key": "w2",
        "cloth": {"on": true, "strength": 0.8, "volume": 0.3}, "color": "People/Genesis 9/Hair/Lena/Materials/Auburn.duf"},
       {"rel": "People/Genesis 9/Hair/Lena/Lena.duf", "visible": true, "label": "Lena Curls", "id": 5, "key": "w2.1"},
       {"rel": "People/Genesis 9/Clothing/Shirt.duf", "visible": false, "label": "Shirt", "id": 6, "key": "w3", "tight": 0.5, "fit": "common"},
       {"rel": "People/Genesis 9/Clothing/Boots.duf", "visible": true, "label": "Boots", "color": null},
       {"visible": true, "label": "Nameless"}],
     "morphs": {"body_bs_LoosenNeck@w3": 0.4}, "pose": [], "materials": {}, "materialPresets": []}}]})";

fv::io::SceneSave saveOf(const fv::io::SceneFile& file) {
  return {.original = file.json, .props = file.props};
}
}  // namespace

TEST(SceneWorn, EveryItemTheOldAppWroteIsRead) {
  const auto file = readSceneFile(writeFile("old.fvscene", kOldScene));
  ASSERT_TRUE(file.ok()) << file.error;
  ASSERT_EQ(file.props.size(), 1u);
  const std::vector<SceneProp::Worn>& worn = file.props[0].worn;
  ASSERT_EQ(worn.size(), 4u);  // the one that names no file left out
  EXPECT_EQ(worn[0].asset, "People/Genesis 9/Hair/Lena/Lena.duf");
  EXPECT_EQ(worn[0].label, "Lena Cap");
  EXPECT_EQ(worn[0].key, "w2");
  EXPECT_EQ(worn[0].id, 4);
  EXPECT_TRUE(worn[0].visible);
  EXPECT_EQ(worn[0].color, "People/Genesis 9/Hair/Lena/Materials/Auburn.duf");
  EXPECT_EQ(worn[1].key, "w2.1");
  EXPECT_FALSE(worn[1].color);  // as it was worn
  // hidden: read all the same, as the old app put it on and hid it
  EXPECT_FALSE(worn[2].visible);
  EXPECT_EQ(worn[2].key, "w3");
  // an old file's: no key, no number, its own colour chosen
  EXPECT_EQ(worn[3].key, "");
  EXPECT_EQ(worn[3].id, 0);
  EXPECT_EQ(worn[3].color, "");
  // its own dial named by its item's key, kept as the file has it
  ASSERT_EQ(file.props[0].morphs.size(), 1u);
  EXPECT_EQ(file.props[0].morphs[0].first, "body_bs_LoosenNeck@w3");
  EXPECT_EQ(fv::io::wornIdentity(worn[0]), "w2");
  EXPECT_EQ(fv::io::wornIdentity(worn[3]), "people/genesis 9/clothing/boots.duf|Boots");
}

TEST(SceneWorn, AFileWrittenAsItWasReadKeepsWhatItWearsAsItWas) {
  const auto        path   = writeFile("same.fvscene", kOldScene);
  const auto        file   = readSceneFile(path);
  fv::io::SceneSave save   = saveOf(file);
  save.props[0].writesWorn = false;  // nothing changed: the record's stays
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));
  EXPECT_EQ(jsonOf(path)["props"][0]["figure"]["worn"], Json::parse(kOldScene)["props"][0]["figure"]["worn"]);
  // written over itself as read: the same, but the entry naming no file, which goes
  save.props[0].writesWorn = true;
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));
  Json wanted = Json::parse(kOldScene)["props"][0]["figure"]["worn"];
  wanted.erase(4);
  EXPECT_EQ(jsonOf(path)["props"][0]["figure"]["worn"], wanted);
}

TEST(SceneWorn, WhatItWearsNowIsWrittenOverWhatTheFileHad) {
  const auto        path = writeFile("dressed.fvscene", kOldScene);
  const auto        file = readSceneFile(path);
  fv::io::SceneSave save = saveOf(file);
  SceneProp&        prop = save.props[0];
  prop.writesWorn        = true;
  // the cap shown in its own colour now, the curls taken off, the shirt shown, the boots kept as they
  // were (not put on: their product isn't installed here), a dress put on
  prop.worn[0].color = std::string();
  prop.worn.erase(prop.worn.begin() + 1);
  prop.worn[1].visible = true;
  prop.keptWorn        = {fv::io::wornIdentity(prop.worn[2])};
  prop.worn.erase(prop.worn.begin() + 2);
  prop.worn.push_back({.asset = "People/Genesis 9/Clothing/Dress.duf", .label = "Dress", .key = "w4", .id = 7});
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));
  const Json written = jsonOf(path)["props"][0]["figure"]["worn"];
  ASSERT_EQ(written.size(), 4u);
  // over its entry: its cloth kept, its colour null, its fields in their order
  EXPECT_EQ(written[0]["cloth"]["strength"], 0.8);
  EXPECT_TRUE(written[0]["color"].is_null());
  EXPECT_EQ(written[0].begin().key(), "rel");
  // shown, its fit and tightness kept
  EXPECT_EQ(written[1]["key"], "w3");
  EXPECT_EQ(written[1]["visible"], true);
  EXPECT_EQ(written[1]["tight"], 0.5);
  EXPECT_EQ(written[1]["fit"], "common");
  // the one it couldn't put on, as it was and where it was: the old app wears the list in its order, and
  // its "#n" material keys count in it
  EXPECT_EQ(written[2], Json::parse(kOldScene)["props"][0]["figure"]["worn"][3]);
  // the new one as the old app wrote one, last
  EXPECT_EQ(written[3], Json::parse(R"({"rel": "People/Genesis 9/Clothing/Dress.duf", "visible": true, "label": "Dress", "id": 7, "key": "w4"})"));
  // and read back as written
  const auto again = readSceneFile(path);
  ASSERT_TRUE(again.ok()) << again.error;
  ASSERT_EQ(again.props[0].worn.size(), 4u);
  EXPECT_EQ(again.props[0].worn[0].color, "");
  EXPECT_EQ(again.props[0].worn[3].key, "w4");
  EXPECT_EQ(again.props[0].worn[3].id, 7);
}

TEST(SceneWorn, AKeyGivenAgainToAnotherFileTakesNothingOfTheEntryItHad) {
  // the shirt (w3, its fit and tightness in the file) taken off, trousers put on and given its key again
  const auto        path = writeFile("reused.fvscene", kOldScene);
  const auto        file = readSceneFile(path);
  fv::io::SceneSave save = saveOf(file);
  SceneProp&        prop = save.props[0];
  prop.writesWorn        = true;
  prop.keptWorn          = {fv::io::wornIdentity(prop.worn[3])};
  prop.worn = {prop.worn[0],
               prop.worn[1],
               {.asset = "People/Genesis 9/Clothing/Trousers.duf", .label = "Trousers", .key = "w3", .id = 9}};
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));
  const Json written = jsonOf(path)["props"][0]["figure"]["worn"];
  ASSERT_EQ(written.size(), 4u);
  // the boots kept in their place, after the curls; the trousers a record of their own, not the shirt's
  EXPECT_EQ(written[2], Json::parse(kOldScene)["props"][0]["figure"]["worn"][3]);
  EXPECT_EQ(written[3], Json::parse(R"({"rel": "People/Genesis 9/Clothing/Trousers.duf", "visible": true, "label": "Trousers", "id": 9, "key": "w3"})"));
}

TEST(SceneWorn, ANewFiguresRecordHasWhatItWears) {
  const auto        path = writeFile("new.fvscene", R"({"version": 3, "props": []})");
  fv::io::SceneSave save{.original = readSceneFile(path).json};
  save.props.push_back(
      {.id       = "p:1",
       .kind     = SceneProp::Kind::Daz,
       .kindName = "character",
       .name     = "Leyla",
       .asset    = "People/Genesis 9/Characters/Leyla 9.duf",
       .worn = {{.asset = "People/Genesis 9/Hair/Lena/Lena.duf", .label = "Lena Cap", .key = "w1", .id = 1, .visible = false, .color = "People/Genesis 9/Hair/Lena/Materials/Auburn.duf"}},
       .writesWorn = true});
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));
  const auto again = readSceneFile(path);
  ASSERT_TRUE(again.ok()) << again.error;
  ASSERT_EQ(again.props.size(), 1u);
  EXPECT_EQ(again.props[0].worn, save.props[0].worn);
}
