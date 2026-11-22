// A scene file's backdrop record (io/scene_backdrop.hpp), as the old app wrote and read it: read whole
// over the defaults, held in its ranges, from the raster's keys in a file from before it was its own;
// written back where it changed, whole into a file that had none, what this app doesn't read kept.

#include "engine/io/scene_file.hpp"

#include <gtest/gtest.h>
#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party

#include <filesystem>
#include <fstream>
#include <string>

using fv::io::readSceneFile;
using fv::io::writeSceneFile;
using fv::scene::Backdrop;
using fv::scene::BackdropBody;

namespace {

using Json = nlohmann::ordered_json;

std::filesystem::path writeFile(const std::string& name, const std::string& text) {
  const std::filesystem::path folder = std::filesystem::path(testing::TempDir()) / "fv_scene_backdrop";
  std::filesystem::create_directories(folder);
  std::ofstream(folder / name, std::ios::binary) << text;
  return folder / name;
}

Json jsonOf(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return Json::parse(in);
}

// samples/00.fvscene's, as the old app saved it: a planet from a file, with a gas giant in its sky
constexpr char kPlanetScene[] = R"({
  "version": 3,
  "app": "Figure Viewer",
  "props": [],
  "raster": {"ground": "water", "exposure": 1},
  "backdrop": {
    "kind": "planet", "seed": 11, "size": 60, "density": 1, "relief": 1, "air": 6, "mature": false,
    "wind": 11, "windFrom": 90, "radius": 100, "sea": 0.65, "waves": 0.5, "places": 1, "planet": "home",
    "bodies": [{"radius": 1995.2623149688789, "distance": 3990.5246299377577, "azimuth": -63,
                "elevation": 30, "color": "#c7ab88", "kind": "gas"}],
    "someday": "a key of a later app's"
  }
})";

fv::io::SceneSave saveOf(const fv::io::SceneFile& file, const Backdrop& now) {
  // the rest as it was, so only the backdrop is written
  fv::scene::Stage stage;
  stage.backdrop = now;
  return {.original        = file.json,
          .stage           = stage,
          .wasLook         = stage.look,
          .wasSurroundings = stage.surroundings,
          .wasView         = stage.view,
          .wasBackdrop     = file.backdrop,
          .props           = file.props};
}

}  // namespace

TEST(SceneBackdrop, ReadsThePlanetAsTheOldAppSavedIt) {
  const auto file = readSceneFile(writeFile("planet.fvscene", kPlanetScene));
  ASSERT_TRUE(file.ok()) << file.error;
  const Backdrop& b = file.backdrop;
  EXPECT_EQ(b.kind, Backdrop::Kind::Planet);
  EXPECT_EQ(b.seed, 11);
  EXPECT_EQ(b.radiusKm, 100.0);
  EXPECT_EQ(b.sea, 0.65);
  EXPECT_EQ(b.wind, 11.0);
  EXPECT_EQ(b.planet, "home");
  ASSERT_EQ(b.bodies.size(), 1u);
  EXPECT_EQ(b.bodies[0].radiusKm, 1995.2623149688789) << "a double, as the app's sliders made it";
  EXPECT_EQ(b.bodies[0].distanceKm, 3990.5246299377577);
  EXPECT_EQ(b.bodies[0].azimuthDeg, -63.0);
  EXPECT_EQ(b.bodies[0].color, 0xc7ab88u);
  EXPECT_EQ(b.bodies[0].kind, BackdropBody::Kind::Gas);
}

TEST(SceneBackdrop, WhatIsntAValueIsTheDefaultsAndWhatIsOutOfRangeIsHeld) {
  const auto file = readSceneFile(writeFile("odd.fvscene", R"({"version": 3, "props": [], "backdrop": {
    "kind": "jungle", "seed": 2.6, "air": 100, "sea": "lots", "radius": 1, "planet": "C:/planets/home",
    "bodies": [{"radius": 10, "distance": 5, "azimuth": 270, "color": "red", "kind": "ice"}, {}, {}, {}, {}, {}]}})"));
  ASSERT_TRUE(file.ok()) << file.error;
  const Backdrop& b = file.backdrop;
  EXPECT_EQ(b.kind, Backdrop::Kind::None);
  EXPECT_EQ(b.seed, 3);
  EXPECT_EQ(b.air, Backdrop::kAir.to);
  EXPECT_EQ(b.sea, Backdrop::kDefaultSea);
  EXPECT_EQ(b.radiusKm, Backdrop::kRadiusKm.from);
  EXPECT_TRUE(b.planet.empty());
  ASSERT_EQ(b.bodies.size(), Backdrop::kMostBodies);
  EXPECT_EQ(b.bodies[0].distanceKm, 20.0) << "twice its radius";
  EXPECT_DOUBLE_EQ(b.bodies[0].azimuthDeg, -90.0);
  EXPECT_EQ(b.bodies[0].color, BackdropBody::kDefaultColor);
  EXPECT_EQ(b.bodies[0].kind, BackdropBody::Kind::Rock);
  EXPECT_EQ(b.bodies[1], BackdropBody{});
  // a file with none: nothing round the scene
  EXPECT_EQ(readSceneFile(writeFile("none.fvscene", R"({"version": 3, "props": []})")).backdrop, Backdrop{});
}

TEST(SceneBackdrop, AFileFromBeforeTheRecordHasItAmongItsRaster) {
  const auto file = readSceneFile(writeFile("raster.fvscene", R"({"version": 3, "props": [],
    "raster": {"exposure": 1, "backdrop": "forest", "backdropSeed": 7, "backdropRelief": 0.5, "backdropWind": 30}})"));
  ASSERT_TRUE(file.ok()) << file.error;
  EXPECT_EQ(file.backdrop.kind, Backdrop::Kind::Forest);
  EXPECT_EQ(file.backdrop.seed, 7);
  EXPECT_EQ(file.backdrop.relief, 0.5);
  EXPECT_EQ(file.backdrop.wind, 30.0);
  EXPECT_EQ(file.backdrop.size, Backdrop::kDefaultSize);
  // saved, it is a record of its own and the raster keeps none of it, as the old app saved it
  const std::filesystem::path path = writeFile("raster again.fvscene", "");
  ASSERT_TRUE(writeSceneFile(path, saveOf(file, file.backdrop)));
  const Json json = jsonOf(path);
  EXPECT_EQ(json.at("backdrop").at("kind"), "forest");
  EXPECT_EQ(json.at("backdrop").at("seed"), 7);
  EXPECT_FALSE(json.at("raster").contains("backdrop"));
  EXPECT_FALSE(json.at("raster").contains("backdropSeed"));
  EXPECT_EQ(json.at("raster").at("exposure"), 1);
  EXPECT_EQ(readSceneFile(path).backdrop, file.backdrop);
}

TEST(SceneBackdrop, ASaveWritesWhatChangedAndKeepsTheRest) {
  const std::filesystem::path original = writeFile("planet.fvscene", kPlanetScene);
  const auto                  file     = readSceneFile(original);
  ASSERT_TRUE(file.ok()) << file.error;
  // as it was read: the same file, every key and its value
  const std::filesystem::path same = writeFile("planet same.fvscene", "");
  ASSERT_TRUE(writeSceneFile(same, saveOf(file, file.backdrop)));
  EXPECT_EQ(jsonOf(same), jsonOf(original));
  // the waves and a body moved: those, and the rest as the file had them (a later app's key too)
  Backdrop changed                 = file.backdrop;
  changed.waves                    = 0.2;
  changed.bodies[0].elevationDeg   = 45.0;
  const std::filesystem::path path = writeFile("planet changed.fvscene", "");
  ASSERT_TRUE(writeSceneFile(path, saveOf(file, changed)));
  const Json json = jsonOf(path);
  EXPECT_EQ(json.at("backdrop").at("waves"), 0.2);
  EXPECT_EQ(json.at("backdrop").at("bodies")[0].at("elevation"), 45.0);
  EXPECT_EQ(json.at("backdrop").at("bodies")[0].at("radius"), 1995.2623149688789);
  EXPECT_EQ(json.at("backdrop").at("someday"), "a key of a later app's");
  EXPECT_EQ(json.at("backdrop").at("radius"), 100);
  EXPECT_EQ(readSceneFile(path).backdrop, changed);
}

TEST(SceneBackdrop, ANewFileHasTheRecordWholeAsTheOldAppWroteIt) {
  Backdrop b;
  b.kind   = Backdrop::Kind::Planet;
  b.seed   = 5;
  b.bodies = {BackdropBody{}, BackdropBody{.azimuthDeg = 110.0, .kind = BackdropBody::Kind::Gas}};
  fv::scene::Stage stage;
  stage.backdrop                   = b;
  const std::filesystem::path path = writeFile("new.fvscene", "");
  ASSERT_TRUE(writeSceneFile(path, {.stage = stage}));
  const Json               record = jsonOf(path).at("backdrop");
  std::vector<std::string> keys;
  for(const auto& [key, value] : record.items())
    keys.push_back(key);
  // the old app's backdropPatch, in its order
  EXPECT_EQ(keys, (std::vector<std::string>{"kind", "seed", "size", "density", "relief", "air", "mature", "wind",
                                            "windFrom", "radius", "sea", "waves", "places", "planet", "bodies"}));
  EXPECT_EQ(record.at("kind"), "planet");
  EXPECT_EQ(record.at("bodies")[1].at("kind"), "gas");
  EXPECT_EQ(record.at("bodies")[0].at("color"), "#9a958e");
  EXPECT_EQ(readSceneFile(path).backdrop, b);
}
