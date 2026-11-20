#include "engine/io/scene_file.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <string>

using fv::io::readSceneFile;

namespace {

std::filesystem::path writeFile(const std::string& name, const std::string& text) {
  const std::filesystem::path folder = std::filesystem::path(testing::TempDir()) / "fv_scene_file";
  std::filesystem::create_directories(folder);
  std::ofstream(folder / name, std::ios::binary) << text;
  return folder / name;
}

bool hasNote(const fv::io::SceneFile& file, std::string_view words) {
  return std::ranges::any_of(file.notes, [&](const std::string& note) { return note.find(words) != std::string::npos; });
}

}  // namespace

TEST(SceneFile, ReadsTheFreeViewAndTheLookAndNotesWhatIsntDrawnYet) {
  // the port test's file, as the app wrote it, cut to what matters here
  const auto file = readSceneFile(writeFile("port.fvscene", R"({
  "version": 3, "app": "Figure Viewer", "subdivision": 2,
  "props": [{"id": "p:5", "kind": "character", "name": "Eira HD for G9 Feminine"}],
  "view": {"active": null, "free": {"position": [-0.09638, 0.84045, 5.37753], "target": [1e-05, 0.80744, 0.01634],
           "up": [0, 1, 0], "lens": {"focalLength": 85, "dof": false}}},
  "lighting": {"envSource": "studio", "background": "blurred"},
  "raster": {"ground": "floor", "toneMap": "aces", "exposure": 0.65, "exposureMode": "simple"},
  "backdrop": {"kind": "none"}
})"));
  ASSERT_TRUE(file.ok()) << file.error;
  ASSERT_TRUE(file.view);
  EXPECT_NEAR(file.view->eye.z, 5.37753f, 1e-6f);
  EXPECT_NEAR(file.view->target.y, 0.80744f, 1e-6f);
  EXPECT_FLOAT_EQ(file.view->focalLengthMm, 85.0f);
  EXPECT_FLOAT_EQ(file.look.exposure, 0.65f);
  EXPECT_TRUE(hasNote(file, "prop"));
  EXPECT_TRUE(hasNote(file, "lighting (studio)"));
  EXPECT_TRUE(hasNote(file, "ground (floor)"));
  EXPECT_FALSE(hasNote(file, "backdrop"));  // "none" is nothing to draw
  EXPECT_FALSE(hasNote(file, "tone map"));  // ACES is drawn
}

TEST(SceneFile, WhatItAsksForThatIsntDrawnYetIsNotedAndTheRestStillRead) {
  const auto file = readSceneFile(writeFile("asks.fvscene", R"({
  "version": 4,
  "view": {"active": "c:2", "free": {"position": [0, 1, 4], "target": [0, 1, 0], "up": [1, 0, 0],
           "lens": {"focalLength": 50, "dof": true}}},
  "raster": {"toneMap": "agx", "exposure": 2, "exposureMode": "physical"}
})"));
  ASSERT_TRUE(file.ok()) << file.error;
  ASSERT_TRUE(file.view);
  EXPECT_FLOAT_EQ(file.view->focalLengthMm, 50.0f);
  EXPECT_FLOAT_EQ(file.look.exposure, 2.0f);
  for(const char* words : {"version 4", "camera \"c:2\"", "upright", "depth of field", "agx", "physical"})
    EXPECT_TRUE(hasNote(file, words)) << words;
}

TEST(SceneFile, AFileWithoutAViewOrALookKeepsTheDefaults) {
  const auto file = readSceneFile(writeFile("bare.fvscene", R"({"version": 3, "props": []})"));
  ASSERT_TRUE(file.ok()) << file.error;
  EXPECT_FALSE(file.view);
  EXPECT_FLOAT_EQ(file.look.exposure, fv::scene::Look::kDefaultExposure);
  EXPECT_TRUE(file.notes.empty());
}

TEST(SceneFile, SectionsWithNothingToNameAreNotedPlainlyOrNotAtAll) {
  const auto file = readSceneFile(writeFile("plain.fvscene", R"({
  "version": 3, "lighting": {}, "backdrop": {}, "raster": {"exposure": 1e300},
  "view": {"free": {"position": [0, 1, 4], "target": [0, 1, 0], "up": [0, 0, 0]}}
})"));
  ASSERT_TRUE(file.ok()) << file.error;
  EXPECT_TRUE(hasNote(file, "its lighting isn't drawn yet"));
  EXPECT_FALSE(hasNote(file, "()"));
  EXPECT_FALSE(hasNote(file, "backdrop"));  // no kind: nothing to draw
  EXPECT_TRUE(hasNote(file, "upright"));    // an up of no length isn't +Y
  EXPECT_FLOAT_EQ(file.look.exposure, fv::scene::Look::kDefaultExposure);  // past a float's range: not taken
}

TEST(SceneFile, AViewThatIsntNumbersIsLeftOutWithANote) {
  const auto file =
      readSceneFile(writeFile("bad_view.fvscene", R"({"version": 3, "view": {"free": {"position": [0, "one", 4], "target": [0, 0, 0]}}})"));
  ASSERT_TRUE(file.ok()) << file.error;
  EXPECT_FALSE(file.view);
  EXPECT_TRUE(hasNote(file, "isn't three numbers"));
}

TEST(SceneFile, BrokenJsonAndOtherJsonAreRefusedNamingTheFile) {
  const auto broken = readSceneFile(writeFile("broken.fvscene", R"({"version": 3, "view": )"));
  EXPECT_FALSE(broken.ok());
  EXPECT_NE(broken.error.find("broken.fvscene"), std::string::npos) << broken.error;
  EXPECT_NE(broken.error.find("parse error"), std::string::npos) << broken.error;

  const auto other = readSceneFile(writeFile("other.fvscene", R"({"asset": {"version": "2.0"}})"));
  EXPECT_FALSE(other.ok());
  EXPECT_NE(other.error.find("isn't a Figure Viewer scene"), std::string::npos) << other.error;

  const auto missing = readSceneFile(std::filesystem::path(testing::TempDir()) / "nothing.fvscene");
  EXPECT_FALSE(missing.ok());
  EXPECT_NE(missing.error.find("nothing.fvscene"), std::string::npos) << missing.error;
}
