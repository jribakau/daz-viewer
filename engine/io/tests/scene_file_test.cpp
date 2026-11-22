#include "engine/io/scene_file.hpp"
#include "engine/scene/sun_path.hpp"

#include <glm/gtc/quaternion.hpp>
#include <gtest/gtest.h>
#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party

#include <algorithm>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>

using fv::io::readSceneFile;
using fv::scene::Environment;
using fv::scene::Ground;
using fv::scene::Look;
using fv::scene::Sun;
using fv::scene::Surroundings;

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

// Every note, a line each, for a failure's message
std::string notesOf(const fv::io::SceneFile& file) {
  std::string all;
  for(const std::string& note : file.notes)
    all += note + "\n";
  return all;
}

// `to` with the file's changes made
template <class T>
T applied(const fv::io::Changes<T>& changes, T to = {}) {
  changes.applyTo(to);
  return to;
}

}  // namespace

TEST(SceneFile, ReadsTheFreeViewTheLookAndTheLightingAndNotesWhatIsntDrawnYet) {
  // the port test's file, as the app wrote it, cut to what matters here
  const auto file = readSceneFile(writeFile("port.fvscene", R"({
  "version": 3, "app": "Figure Viewer", "subdivision": 2,
  "props": [{"id": "p:5", "kind": "character", "name": "Eira HD for G9 Feminine"}],
  "view": {"active": null, "free": {"position": [-0.09638, 0.84045, 5.37753], "target": [1e-05, 0.80744, 0.01634],
           "up": [0, 1, 0], "lens": {"focalLength": 85, "dof": false}}},
  "lighting": {"envSource": "studio", "envIntensity": 1, "envRotation": 0, "background": "blurred",
               "backgroundColor": "#2a2d33", "backgroundBlur": 0.35, "sunEnabled": true, "sunIntensity": 2.2,
               "sunAzimuth": 35, "sunElevation": 50, "sunColor": "#fff4e6", "sunShadowSoftness": 133.33333333333334,
               "hazeEnabled": false, "rainEnabled": false,
               "mix": {"sky": {"on": true, "stops": 0, "tint": "#ffffff"}, "sun": {"on": true, "stops": 0, "tint": "#FFFFFF"}}},
  "raster": {"ground": "floor", "groundWater": 0, "toneMap": "aces", "exposure": 0.65, "exposureMode": "simple"},
  "backdrop": {"kind": "none"}
})"));
  ASSERT_TRUE(file.ok()) << file.error;
  ASSERT_TRUE(file.view);
  EXPECT_NEAR(file.view->eye.z, 5.37753f, 1e-6f);
  EXPECT_NEAR(file.view->target.y, 0.80744f, 1e-6f);
  EXPECT_FLOAT_EQ(file.view->lens.focalLengthMm, 85.0f);
  EXPECT_FLOAT_EQ(applied(file.look).exposure, 0.65f);
  EXPECT_EQ(applied(file.look).toneMap, Look::ToneMap::Aces);

  // from lighting unlike the file's, so each value is seen to be set
  Surroundings before;
  before.environment.source     = Environment::Source::None;
  before.environment.background = Environment::Background::Color;
  before.environment.blur       = 0.0f;
  before.sun                    = {.on = false, .azimuthDeg = 0.0f, .elevationDeg = 10.0f, .softness = 1.0f};
  before.ground.mode            = Ground::Mode::Off;
  const Surroundings light      = applied(file.surroundings, before);
  EXPECT_EQ(light.environment.source, Environment::Source::Studio);
  EXPECT_EQ(light.environment.background, Environment::Background::Blurred);
  EXPECT_FLOAT_EQ(light.environment.blur, 0.35f);
  EXPECT_NEAR(light.environment.backgroundColor.z, 0.0331048f, 1e-6f);  // #2a2d33's blue, linear
  EXPECT_TRUE(light.sun.on);
  EXPECT_FLOAT_EQ(light.sun.azimuthDeg, 35.0f);
  EXPECT_FLOAT_EQ(light.sun.elevationDeg, 50.0f);
  EXPECT_NEAR(light.sun.softness, 133.333333f, 1e-4f);
  EXPECT_EQ(light.ground.mode, Ground::Mode::Floor);

  // the figure is a prop of the file's, which the session loads; a white tint in capitals is still
  // white, so nothing of the light is noted
  ASSERT_EQ(file.props.size(), 1u);
  EXPECT_EQ(file.props[0].kind, fv::io::SceneProp::Kind::Daz);
  EXPECT_TRUE(file.notes.empty()) << notesOf(file);
}

TEST(SceneFile, LightingTheFileDoesntGiveStaysAsItWas) {
  Surroundings light;
  light.environment.source = Environment::Source::Plain;
  light.sun.azimuthDeg     = 200.0f;

  // a ground alone leaves the environment and the sun
  const auto groundOnly = readSceneFile(writeFile("ground_only.fvscene", R"({"version": 3, "raster": {"ground": "off"}})"));
  ASSERT_TRUE(groundOnly.ok()) << groundOnly.error;
  EXPECT_TRUE(groundOnly.look.empty());  // nor does it change the exposure
  groundOnly.surroundings.applyTo(light);
  EXPECT_EQ(light.ground.mode, Ground::Mode::Off);
  EXPECT_EQ(light.environment.source, Environment::Source::Plain);
  EXPECT_EQ(light.sun.azimuthDeg, 200.0f);

  // and lighting alone doesn't bring the floor back
  const auto sunOnly = readSceneFile(writeFile("sun_only.fvscene", R"({"version": 3, "lighting": {"sunElevation": 20}})"));
  ASSERT_TRUE(sunOnly.ok()) << sunOnly.error;
  sunOnly.surroundings.applyTo(light);
  EXPECT_EQ(light.sun.elevationDeg, 20.0f);
  EXPECT_EQ(light.sun.azimuthDeg, 200.0f);
  EXPECT_EQ(light.environment.source, Environment::Source::Plain);
  EXPECT_EQ(light.ground.mode, Ground::Mode::Off);
}

TEST(SceneFile, OtherSourcesAndGroundsAreReadOrStoodInForWithANote) {
  const auto plain = readSceneFile(writeFile("plain.fvscene", R"({"version": 3,
  "lighting": {"envSource": "plain", "plainColor": "#ffffff", "background": "color", "backgroundColor": "#000000",
               "sunEnabled": false, "mix": {"lamps": {"on": true, "stops": 1, "tint": "#ffffff"}}},
  "raster": {"ground": "off"}})"));
  ASSERT_TRUE(plain.ok()) << plain.error;
  const Surroundings plainLight = applied(plain.surroundings);
  EXPECT_EQ(plainLight.environment.source, Environment::Source::Plain);
  EXPECT_EQ(plainLight.environment.plainColor, glm::vec3(1.0f));
  EXPECT_EQ(plainLight.environment.background, Environment::Background::Color);
  EXPECT_EQ(plainLight.environment.backgroundColor, glm::vec3(0.0f));
  EXPECT_FALSE(plainLight.sun.on);
  EXPECT_EQ(plainLight.ground.mode, Ground::Mode::Off);
  // the light mix is drawn: read, not noted
  EXPECT_FLOAT_EQ(plainLight.mix[fv::scene::LightMix::Group::Lamps].stops, 1.0f);
  EXPECT_FALSE(hasNote(plain, "light mix"));

  const auto sky = readSceneFile(writeFile("sky.fvscene", R"({"version": 3,
  "lighting": {"envSource": "sky", "sunColor": "fff4e6", "sunElevation": 120, "background": "stars",
               "hazeEnabled": true, "rainEnabled": true},
  "raster": {"ground": "catcher", "groundWater": 0.5}})"));
  ASSERT_TRUE(sky.ok()) << sky.error;
  const Surroundings skyLight = applied(sky.surroundings);
  EXPECT_EQ(skyLight.environment.source, Environment::Source::Sky);  // the physical sky (scene_sky_test.cpp)
  EXPECT_FALSE(hasNote(sky, "sky environment"));
  EXPECT_EQ(skyLight.ground.mode, Ground::Mode::Catcher);
  EXPECT_TRUE(hasNote(sky, "\"stars\"")) << notesOf(sky);
  // the haze, the rain, the catcher and the ground's water are drawn: read, not noted
  for(const char* words : {"catcher", "haze", "rain", "water"})
    EXPECT_FALSE(hasNote(sky, words)) << words << "\n" << notesOf(sky);
  EXPECT_TRUE(skyLight.haze.on);
  EXPECT_TRUE(skyLight.rain.on);
  EXPECT_FLOAT_EQ(skyLight.ground.wet, 0.5f);
  // a colour without its hash, an elevation past the zenith and an unknown background change nothing
  EXPECT_EQ(skyLight.sun.color, Sun{}.color);
  EXPECT_EQ(skyLight.sun.elevationDeg, Sun{}.elevationDeg);
  EXPECT_EQ(skyLight.environment.background, Environment{}.background);

  const auto lava = readSceneFile(writeFile("lava.fvscene", R"({"version": 3, "raster": {"ground": "lava"}})"));
  ASSERT_TRUE(lava.ok()) << lava.error;
  EXPECT_TRUE(lava.surroundings.empty());
  EXPECT_TRUE(hasNote(lava, "\"lava\"")) << notesOf(lava);
}

TEST(SceneFile, AMixTheAppWouldntTakeDoesNothing) {
  // another group, and a tint that isn't "#rrggbb", are dropped by the app as they are read
  const auto file = readSceneFile(writeFile("mix.fvscene", R"({"version": 3,
  "lighting": {"mix": {"moon": {"stops": 3}, "sky": {"tint": "white"}, "sun": {"tint": null, "on": "no"}}}})"));
  ASSERT_TRUE(file.ok()) << file.error;
  EXPECT_FALSE(hasNote(file, "light mix")) << notesOf(file);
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
  EXPECT_FLOAT_EQ(file.view->lens.focalLengthMm, 50.0f);
  EXPECT_FLOAT_EQ(applied(file.look).exposure, 2.0f);
  // a tone map that isn't drawn yet is stood in for by Neutral, whatever the look had
  EXPECT_EQ(applied(file.look, Look{.toneMap = Look::ToneMap::Aces}).toneMap, Look::ToneMap::Neutral);
  for(const char* words :
      {"version 4", "\"c:2\", which isn't a camera", "free view stands in", "agx tone map", "Neutral stands in", "physical"})
    EXPECT_TRUE(hasNote(file, words)) << words;
  // its up a quarter turn about the line of sight: the free view leans so, as the old app kept it
  EXPECT_NEAR(file.view->rollDeg, -90.0f, 1e-3f);
  EXPECT_FALSE(hasNote(file, "upright")) << notesOf(file);
}

TEST(SceneFile, TheToneMapIsReadAndOneTheFileDoesntGiveStaysAsItWas) {
  const auto neutral = readSceneFile(writeFile("neutral.fvscene", R"({"version": 3, "raster": {"toneMap": "neutral"}})"));
  ASSERT_TRUE(neutral.ok()) << neutral.error;
  EXPECT_EQ(applied(neutral.look, Look{.toneMap = Look::ToneMap::Aces}).toneMap, Look::ToneMap::Neutral);
  EXPECT_TRUE(neutral.notes.empty()) << notesOf(neutral);  // drawn as asked: nothing to note

  const auto aces = readSceneFile(writeFile("aces.fvscene", R"({"version": 3, "raster": {"toneMap": "aces"}})"));
  ASSERT_TRUE(aces.ok()) << aces.error;
  EXPECT_EQ(applied(aces.look).toneMap, Look::ToneMap::Aces);
  EXPECT_TRUE(aces.notes.empty()) << notesOf(aces);

  // an exposure alone leaves the tone map, and a tone map that isn't a name gives nothing to change
  const auto exposure =
      readSceneFile(writeFile("exposure.fvscene", R"({"version": 3, "raster": {"exposure": 2, "toneMap": 3}})"));
  ASSERT_TRUE(exposure.ok()) << exposure.error;
  const Look look = applied(exposure.look, Look{.toneMap = Look::ToneMap::Aces});
  EXPECT_EQ(look.toneMap, Look::ToneMap::Aces);
  EXPECT_FLOAT_EQ(look.exposure, 2.0f);
}

TEST(SceneFile, ItsSubdivisionIsOneTheAppOffersElseNone) {
  EXPECT_EQ(readSceneFile(writeFile("subd2.fvscene", R"({"version": 3, "subdivision": 2})")).subdivision, 2);
  EXPECT_EQ(readSceneFile(writeFile("subd0.fvscene", R"({"version": 3, "subdivision": 0})")).subdivision, 0);
  EXPECT_FALSE(readSceneFile(writeFile("subd5.fvscene", R"({"version": 3, "subdivision": 5})")).subdivision);
  EXPECT_FALSE(readSceneFile(writeFile("subdhalf.fvscene", R"({"version": 3, "subdivision": 1.5})")).subdivision);
  EXPECT_FALSE(readSceneFile(writeFile("subdnone.fvscene", R"({"version": 3})")).subdivision);
}

TEST(SceneFile, AFileWithoutAViewALookOrLightingChangesNothing) {
  const auto file = readSceneFile(writeFile("bare.fvscene", R"({"version": 3, "props": []})"));
  ASSERT_TRUE(file.ok()) << file.error;
  EXPECT_FALSE(file.view);
  EXPECT_TRUE(file.look.empty());
  EXPECT_TRUE(file.surroundings.empty());
  EXPECT_TRUE(file.notes.empty()) << notesOf(file);
}

TEST(SceneFile, SectionsWithNothingToNameAreNotedPlainlyOrNotAtAll) {
  const auto file = readSceneFile(writeFile("plain.fvscene", R"({
  "version": 3, "lighting": {}, "backdrop": {}, "raster": {"exposure": 1e300},
  "view": {"free": {"position": [0, 1, 4], "target": [0, 1, 0], "up": [0, 0, 0]}}
})"));
  ASSERT_TRUE(file.ok()) << file.error;
  EXPECT_TRUE(file.surroundings.empty());  // an empty block gives nothing to change
  EXPECT_FALSE(hasNote(file, "()"));
  EXPECT_FALSE(hasNote(file, "backdrop"));  // no kind: nothing to draw
  EXPECT_TRUE(hasNote(file, "upright"));    // an up of no length isn't +Y
  EXPECT_TRUE(file.look.empty());           // an exposure past a float's range isn't taken
}

TEST(SceneFile, AViewThatIsntNumbersIsLeftOutWithANote) {
  const auto file = readSceneFile(
      writeFile("bad_view.fvscene", R"({"version": 3, "view": {"free": {"position": [0, "one", 4], "target": [0, 0, 0]}}})"));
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

TEST(SceneFile, AnHdrEnvironmentIsFoundWhereItSaysOrBesideTheFileOnceMoved) {
  // where it says: what the app wrote
  const std::filesystem::path sky = writeFile("sky.hdr", "#?RADIANCE\n");
  const std::string           at  = sky.generic_string();
  Environment                 where =
      applied(readSceneFile(writeFile("at.fvscene", R"({"version": 3, "lighting": {"envSource": "hdr", "hdri": ")" + at + R"("}})"))
                  .surroundings)
          .environment;
  EXPECT_EQ(where.source, Environment::Source::Image);
  EXPECT_EQ(where.image, std::filesystem::path(at));

  // moved with the scene file, from a folder that no longer is: its name in an hdri folder beside it
  const std::filesystem::path folder = sky.parent_path() / "hdri";
  std::filesystem::create_directories(folder);
  std::filesystem::copy_file(sky, folder / "moved.hdr", std::filesystem::copy_options::overwrite_existing);
  where = applied(readSceneFile(writeFile("moved.fvscene", R"({"version": 3, "lighting": {"envSource": "hdr", "hdri": "F:/gone/hdri/moved.hdr"}})"))
                      .surroundings)
              .environment;
  EXPECT_EQ(where.source, Environment::Source::Image);
  EXPECT_EQ(where.image, folder / "moved.hdr");
}

TEST(SceneFile, AnHdrEnvironmentThatIsntFoundHasTheStudioStandIn) {
  const auto file =
      readSceneFile(writeFile("lost.fvscene", R"({"version": 3, "lighting": {"envSource": "hdr", "hdri": "F:/gone/lost.hdr"}})"));
  Surroundings was;
  was.environment.source        = Environment::Source::Plain;
  const Environment environment = applied(file.surroundings, was).environment;
  EXPECT_EQ(environment.source, Environment::Source::Studio);
  EXPECT_TRUE(environment.image.empty());
  EXPECT_TRUE(hasNote(file, "lost.hdr isn't found")) << notesOf(file);
}

TEST(SceneFile, ReadsTheImagesGradeWithTheWarmthInTheWhiteBalance) {
  const auto file = readSceneFile(writeFile("graded.fvscene", R"({"version": 3, "raster": {
    "whiteBalance": 5000, "tint": 0.01, "contrast": 1.2, "saturation": 0.8, "vignette": 0.25,
    "grade": {"vibrance": 0.3, "warmth": 50}}})"));
  const Look look = applied(file.look);
  EXPECT_NEAR(look.whiteBalanceK, 1e6f / (1e6f / 5000.0f - 50.0f), 0.5f);  // warmer: a higher white balance
  EXPECT_FLOAT_EQ(look.tint, 0.01f);
  EXPECT_FLOAT_EQ(look.contrast, 1.2f);
  EXPECT_FLOAT_EQ(look.saturation, 0.8f);
  EXPECT_FLOAT_EQ(look.vignette, 0.25f);
  EXPECT_FLOAT_EQ(look.vibrance, 0.3f);

  // out of range: left as it was
  const Look kept = applied(
      readSceneFile(writeFile("wild.fvscene", R"({"version": 3, "raster": {"whiteBalance": 90000, "contrast": 7}})")).look);
  EXPECT_EQ(kept, Look{});
}

TEST(SceneFile, ReadsBloomAndLocalExposure) {
  const auto file = readSceneFile(writeFile("bloom.fvscene", R"({"version": 3, "raster": {
    "bloom": 0.105, "star": 0.4, "localShadows": 0.5, "localHighlights": 0.25}})"));
  ASSERT_TRUE(file.ok()) << file.error;
  const Look look = applied(file.look);
  EXPECT_FLOAT_EQ(look.bloom, 0.105f);
  EXPECT_FLOAT_EQ(look.bloomStar, 0.4f);
  EXPECT_FLOAT_EQ(look.liftShadows, 0.5f);
  EXPECT_FLOAT_EQ(look.holdHighlights, 0.25f);
  EXPECT_TRUE(file.notes.empty()) << notesOf(file);  // drawn as asked

  // out of range, or not a number: left as it was; and a file without them leaves them too
  const Look was{.bloom = 0.1f, .bloomStar = 0.5f, .liftShadows = 0.3f, .holdHighlights = 0.2f};
  const Look kept = applied(readSceneFile(writeFile("wild_bloom.fvscene", R"({"version": 3, "raster": {
    "bloom": 0.5, "star": -1, "localShadows": 2, "localHighlights": "most"}})"))
                                .look,
                            was);
  EXPECT_EQ(kept, was);
  EXPECT_EQ(
      applied(readSceneFile(writeFile("no_bloom.fvscene", R"({"version": 3, "raster": {"exposure": 2}})")).look, was).bloom,
      was.bloom);
}

TEST(SceneFile, ReadsTheLenssDepthOfField) {
  const auto file = readSceneFile(writeFile("dof.fvscene", R"({"version": 3, "view": {"free": {"position": [0, 1, 4], "target": [0, 1, 0],
    "lens": {"focalLength": 85, "dof": true, "fStop": 1.4, "focusMode": "manual", "focusDistance": 2.5, "blades": 7, "bladeRotation": 12}}}})"));
  ASSERT_TRUE(file.view);
  const fv::scene::Lens& lens = file.view->lens;
  EXPECT_TRUE(lens.depthOfField);
  EXPECT_FLOAT_EQ(lens.fStop, 1.4f);
  EXPECT_EQ(lens.focus, fv::scene::Lens::Focus::Distance);
  EXPECT_FLOAT_EQ(lens.focusDistanceM, 2.5f);
  EXPECT_EQ(lens.blades, 7);
  EXPECT_FLOAT_EQ(lens.bladeRotationDeg, 12.0f);
  EXPECT_NEAR(lens.apertureRadiusM(), 0.085f / 2.8f, 1e-6f);  // half of 85 mm over 1.4
  EXPECT_FALSE(hasNote(file, "depth of field")) << notesOf(file);
}

TEST(SceneFile, ItsPropsStandWhereTheirParentsPutThemAndSayWhereTheyComeFrom) {
  const std::filesystem::path model = writeFile("chair.glb", "glTF");
  const auto                  file  = readSceneFile(writeFile("props.fvscene", R"({"version": 3, "props": [
    {"id": "p:2", "kind": "model", "name": "chair", "parent": "p:1", "visible": true,
     "transform": {"t": [0, 0, 2], "r": [0, 0, 0, 1], "s": [2, 2, 2]}, "source": {"path": "F:/gone/props/chair.glb", "rel": null, "format": "glb"}},
    {"id": "p:1", "kind": "group", "name": "Room", "parent": null, "visible": false,
     "transform": {"t": [1, 0, 0], "r": [0, 0.7071068, 0, 0.7071068], "s": [1, 1, 1]}},
    {"id": "p:3", "kind": "character", "name": "Luxe Jet %21Complete", "parent": null, "visible": true,
     "transform": {"t": [0, 0, 0], "r": [0, 0, 0, 1], "s": [1, 1, 1]}, "source": {"path": null, "rel": "People/Genesis 9/Characters/Leyla 9.duf", "format": "duf"},
     "figure": {"worn": [{"id": 1, "rel": "data/Eyes.duf", "visible": true}, {"id": 2, "rel": "data/Hat.duf", "visible": false},
                         {"id": 3, "rel": "data/Hair.duf", "color": "data/Hair Black.duf"}],
                "materialPresets": ["data/Makeup.duf"], "skin": "data/Skin.duf", "eyes": "data/Hazel.duf", "makeup": null,
                "materials": {"Eyebrows_Primary": {"edits": {"alphaMode": "blend", "color": "#FF0000", "irisColor": "#00ff00", "roughness": 7}},
                              "Lips": {"edits": {"color": null}}},
                "morphs": {"Addy Florence Sultry": 1, "Smile": 0.5, "Broken": "x"}, "dforce": true, "dforceMode": "settle",
                "pose": [{"bone": "Genesis9", "kind": "scale", "axis": "general", "value": 0.975},
                         {"bone": "hip", "kind": "rotation", "axis": "y", "value": 72.5},
                         {"bone": "hip", "kind": "translation", "axis": "y", "value": 5.25},
                         {"bone": "hip", "kind": "morph", "axis": "x", "value": 1}]}},
    {"id": "p:4", "kind": "light", "name": "Spot light", "parent": null, "visible": true}]})"));
  ASSERT_TRUE(file.ok()) << file.error;
  ASSERT_EQ(file.props.size(), 4u);
  using Kind = fv::io::SceneProp::Kind;

  const auto& chair = file.props[0];
  EXPECT_EQ(chair.kind, Kind::Model);
  EXPECT_EQ(chair.file, model);  // moved: found beside the scene file
  EXPECT_FALSE(chair.shown);     // its group is hidden
  // scaled, then the group's quarter turn about +Y takes +Z to +X, then its move
  const glm::vec4 at = chair.toWorld * glm::vec4(0, 0, 0, 1);
  EXPECT_NEAR(glm::distance(glm::vec3(at), glm::vec3(3, 0, 0)), 0.0f, 1e-5f);
  EXPECT_NEAR(glm::length(glm::vec3(chair.toWorld[0])), 2.0f, 1e-5f);

  const auto& figure = file.props[2];
  EXPECT_EQ(figure.kind, Kind::Daz);
  EXPECT_EQ(figure.kindName, "character");
  EXPECT_EQ(figure.name, "Luxe Jet !Complete");
  EXPECT_EQ(figure.asset, "People/Genesis 9/Characters/Leyla 9.duf");
  using Worn = fv::io::SceneProp::Worn;
  // what it wears, the hidden hat too (put on and hidden, as the old app did), each with its number
  EXPECT_EQ(figure.worn, (std::vector<Worn>{{.asset = "data/Eyes.duf", .id = 1},
                                            {.asset = "data/Hat.duf", .id = 2, .visible = false},
                                            {.asset = "data/Hair.duf", .id = 3, .color = "data/Hair Black.duf"}}));
  // the presets chosen: the list, the skin and the eyes, and the makeup its own (null)
  EXPECT_EQ(figure.choices.presets, (std::vector<std::string>{"data/Makeup.duf"}));
  EXPECT_EQ(figure.choices.skin, "data/Skin.duf");
  EXPECT_EQ(figure.choices.eyes, "data/Hazel.duf");
  EXPECT_EQ(figure.choices.makeup, "");
  // its material edits, every one the old app made (an iris colour too), a roughness taken within its
  // range as the old renderer took it; an edit taken off isn't one
  ASSERT_EQ(figure.materials.size(), 1u);
  const auto& [brows, edits] = figure.materials[0];
  EXPECT_EQ(brows, "Eyebrows_Primary");
  EXPECT_EQ(edits.text(fv::scene::edit::kAlphaMode), "blend");
  EXPECT_EQ(edits.color(fv::scene::edit::kColor), glm::vec3(1, 0, 0));
  EXPECT_EQ(edits.color(fv::scene::edit::kIrisColor), glm::vec3(0, 1, 0));
  EXPECT_EQ(edits.number(fv::scene::edit::kRoughness), 1.0f);
  // its pose: what isn't a bone's channel is counted in a note
  using Pose = fv::io::SceneProp::PoseValue;
  EXPECT_EQ(figure.pose, (std::vector<Pose>{{"Genesis9", Pose::Kind::Scale, fv::io::SceneProp::kGeneralScaleAxis, 0.975f},
                                            {"hip", Pose::Kind::Rotation, 1, 72.5f},
                                            {"hip", Pose::Kind::Translation, 1, 5.25f}}));
  EXPECT_TRUE(hasNote(file, "1 of Luxe Jet !Complete's pose values")) << notesOf(file);
  // its dials, what isn't a number left out
  EXPECT_EQ(figure.morphs, (std::vector<std::pair<std::string, float>>{{"Addy Florence Sultry", 1.0f}, {"Smile", 0.5f}}));
  EXPECT_TRUE(figure.dforce);  // its dForce hair settles
  EXPECT_FALSE(file.props[0].dforce);
  EXPECT_TRUE(figure.shown);
  EXPECT_EQ(file.props[3].kind, Kind::Light);
  EXPECT_FALSE(file.props[3].light);  // it says nothing of its light
  EXPECT_TRUE(hasNote(file, "Spot light says nothing")) << notesOf(file);
}

TEST(SceneFile, ALightPropsLightAndACameraPropsLensAreReadAndTheViewLooksThroughTheActiveOne) {
  const auto file = readSceneFile(writeFile("lit.fvscene", R"({"version": 3,
  "view": {"active": "p:3", "free": {"position": [0, 1, 4], "target": [0, 1, 0]}},
  "props": [
    {"id": "p:1", "kind": "light", "name": "Key", "parent": null, "visible": true,
     "transform": {"t": [1, 2, 3], "r": [0, 0, 0, 1], "s": [1, 1, 1]},
     "light": {"type": "spot", "color": "#ff0000", "intensity": 20, "radius": 0.105, "inner": 0.2, "outer": 0.9,
               "litMode": "only", "litProps": ["p:9"], "shadowMode": "all", "shadowProps": []}},
    {"id": "p:2", "kind": "light", "name": "Sun", "parent": null, "visible": true,
     "light": {"type": "directional", "intensity": 3, "radius": 696000, "inner": 2, "outer": 3}},
    {"id": "p:3", "kind": "camera", "name": "Camera", "parent": "p:4", "visible": true,
     "transform": {"t": [0, 1, 5], "r": [0, 0, 0, 1], "s": [1, 1, 1]},
     "camera": {"focalLength": 85, "dof": true, "fStop": 2, "focusMode": "manual", "focusDistance": 4, "targetDistance": 7.5, "flash": 0}},
    {"id": "p:4", "kind": "group", "name": "Rig", "parent": null, "visible": true,
     "transform": {"t": [2, 0, 0], "r": [0, 0, 0, 1], "s": [1, 1, 1]}}]})"));
  ASSERT_TRUE(file.ok()) << file.error;
  using Type       = fv::scene::Light::Type;
  const auto& spot = file.props[0].light;
  ASSERT_TRUE(spot);
  EXPECT_EQ(spot->type, Type::Spot);
  EXPECT_EQ(spot->color, glm::vec3(1, 0, 0));
  EXPECT_FLOAT_EQ(spot->intensity, 20.0f);
  EXPECT_FLOAT_EQ(spot->size, 0.105f);
  EXPECT_FLOAT_EQ(spot->innerCone, 0.2f);
  EXPECT_FLOAT_EQ(spot->outerCone, 0.9f);
  EXPECT_TRUE(hasNote(file, "Key's linking")) << notesOf(file);
  // a directional light's radius is a sun's; its cones are a quarter turn at most, the inner within the outer
  const auto& sun = file.props[1].light;
  ASSERT_TRUE(sun);
  EXPECT_EQ(sun->type, Type::Directional);
  EXPECT_NEAR(sun->size, 0.004652f, 1e-5f);
  EXPECT_FLOAT_EQ(sun->outerCone, 1.57079633f);
  EXPECT_FLOAT_EQ(sun->innerCone, sun->outerCone);
  EXPECT_FALSE(hasNote(file, "Sun's linking")) << notesOf(file);
  // the camera, under its group, looks down its -Z at its target, through its lens
  const auto& camera = file.props[2].camera;
  ASSERT_TRUE(camera);
  EXPECT_FLOAT_EQ(camera->lens.focalLengthMm, 85.0f);
  EXPECT_TRUE(camera->lens.depthOfField);
  EXPECT_EQ(camera->lens.focus, fv::scene::Lens::Focus::Distance);
  EXPECT_FLOAT_EQ(camera->targetDistance, 7.5f);
  ASSERT_TRUE(file.view);
  EXPECT_EQ(file.view->eye, glm::vec3(2, 1, 5));
  EXPECT_EQ(file.view->target, glm::vec3(2, 1, -2.5f));
  EXPECT_EQ(file.view->lens, camera->lens);
  EXPECT_FLOAT_EQ(file.view->rollDeg, 0.0f);
}

TEST(SceneFile, ACameraThatLeansIsLookedThroughLeaning) {
  // a quarter turn about its view's axis: its right turned up
  const auto file = readSceneFile(writeFile("lean.fvscene", R"({"version": 3, "view": {"active": "p:1"}, "props": [
    {"id": "p:1", "kind": "camera", "name": "Dutch", "parent": null, "visible": true,
     "transform": {"t": [0, 1, 5], "r": [0, 0, 0.7071068, 0.7071068], "s": [1, 1, 1]}, "camera": {}}]})"));
  ASSERT_TRUE(file.ok()) << file.error;
  ASSERT_TRUE(file.view);
  EXPECT_NEAR(glm::distance(file.view->target, glm::vec3(0, 1, 2)), 0.0f, 1e-5f);  // the default 3 m ahead
  EXPECT_NEAR(file.view->rollDeg, 90.0f, 1e-3f);
  EXPECT_FALSE(hasNote(file, "leans")) << notesOf(file);
}

TEST(SceneFile, AMovedFileIsFoundByTheLongestEndOfItsPathBelowTheSceneOrAFolderAbove) {
  const std::filesystem::path root  = std::filesystem::path(testing::TempDir()) / "fv_moved" / "repo";
  const std::filesystem::path scene = root / "samples";
  std::filesystem::create_directories(root / "resources" / "vehicles");
  std::filesystem::create_directories(scene / "hdri");
  std::ofstream(root / "resources" / "vehicles" / "jet.glb") << "glTF";
  std::ofstream(scene / "hdri" / "sky.hdr") << "#?RADIANCE";
  EXPECT_EQ(fv::io::findMoved("F:/old/repo/resources/vehicles/jet.glb", scene), root / "resources" / "vehicles" / "jet.glb");
  EXPECT_EQ(fv::io::findMoved("F:/old/repo/samples/hdri/sky.hdr", scene), scene / "hdri" / "sky.hdr");
  EXPECT_EQ(fv::io::findMoved("hdri/sky.hdr", scene), scene / "hdri" / "sky.hdr");
  EXPECT_TRUE(fv::io::findMoved("F:/old/repo/nowhere.glb", scene).empty());
}

namespace {

using Json = nlohmann::ordered_json;

Json jsonOf(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return Json::parse(in);
}

// A scene file as the old app wrote one, with what this app doesn't read throughout
constexpr char kRichScene[] = R"({
  "version": 3, "app": "Figure Viewer", "subdivision": 1,
  "props": [
    {"id": "p:3", "kind": "character", "name": "VA Narra", "parent": null, "visible": true,
     "transform": {"t": [0.02, -0.09, 3.28], "r": [0, -0.0610485, 0, 0.9981348], "e": [0, -7, 0], "s": [1, 1, 1]},
     "source": {"path": null, "rel": "People/Genesis 9/Characters/Narra.duf", "format": "duf"},
     "figure": {"worn": [{"rel": "data/Hair.duf", "visible": true, "label": "Hair", "cloth": {"on": null, "strength": 1}}],
                "morphs": {"Smile": 0.5}, "pose": [], "materials": {}, "materialPresets": [], "physics": {"on": false}}},
    {"id": "p:1", "kind": "group", "name": "Rig", "parent": null, "visible": false,
     "transform": {"t": [2, 0, 0], "r": [0, 0, 0, 1], "e": [0, 0, 0], "s": [1, 1, 1]}},
    {"id": "p:2", "kind": "light", "name": "Spot light", "parent": "p:1", "visible": true, "bone": "head",
     "transform": {"t": [0, 2, 1], "r": [0, 0, 0, 1], "s": [1, 1, 1]},
     "light": {"type": "spot", "color": "#ffeedd", "intensity": 20, "radius": 0.1, "inner": 0.2, "outer": 0.5, "group": 3}},
    {"id": "p:4", "kind": "camera", "name": "Camera", "parent": null, "visible": false,
     "camera": {"focalLength": 50, "flash": 0.5}}],
  "view": {"active": null, "free": {"position": [1.2471, 0.13376, 4.31859], "target": [-0.67311, 0.71341, 2.95206],
           "up": [0, 1, 0], "lens": {"focalLength": 24, "dof": false, "fStop": 22, "focusMode": "manual",
           "focusDistance": 1.0074977105350733, "blades": 0, "bladeRotation": 0, "flash": 0}}},
  "lighting": {"envSource": "sky", "envIntensity": 1, "envRotation": 0, "background": "environment",
               "backgroundColor": "#2a2d33", "backgroundBlur": 0.35, "sunEnabled": true, "sunIntensity": 2.2,
               "sunAzimuth": 160, "sunElevation": -4.000000000000013, "sunColor": "#fff4e6",
               "sunShadowSoftness": 133.33333333333334, "sunTime": 20.18, "hazeEnabled": true, "hdri": null},
  "raster": {"ground": "floor", "groundWater": 0, "toneMap": "agx", "exposure": 1, "exposureMode": "simple",
             "whiteBalance": 6500, "tint": 0, "contrast": 1, "saturation": 1, "vignette": 0, "look": null,
             "grade": {"vibrance": 0.1, "warmth": 20}, "bloom": 0.1},
  "render": {"rtxSkinMode": "measured"}
})";

// What a save of `file` as it was read is made of: its stage over `from` (what the app had before it)
fv::io::SceneSave saveOf(const fv::io::SceneFile& file, fv::scene::Stage from = {}) {
  file.look.applyTo(from.look);
  file.surroundings.applyTo(from.surroundings);
  if(file.view)
    from.view = *file.view;
  from.backdrop = file.backdrop;
  return {.original        = file.json,
          .stage           = from,
          .wasLook         = from.look,
          .wasSurroundings = from.surroundings,
          .wasView         = file.view ? std::optional(from.view) : std::nullopt,
          .wasBackdrop     = from.backdrop,
          .props           = file.props};
}

// Whether two reads of a scene file's props are the same
void expectSameProps(const std::vector<fv::io::SceneProp>& a, const std::vector<fv::io::SceneProp>& b) {
  ASSERT_EQ(a.size(), b.size());
  for(size_t i = 0; i < a.size(); ++i) {
    EXPECT_EQ(a[i].id, b[i].id);
    EXPECT_EQ(a[i].parent, b[i].parent);
    EXPECT_EQ(a[i].kind, b[i].kind);
    EXPECT_EQ(a[i].kindName, b[i].kindName);
    EXPECT_EQ(a[i].name, b[i].name);
    EXPECT_EQ(a[i].visible, b[i].visible);
    EXPECT_EQ(a[i].shown, b[i].shown);
    EXPECT_EQ(a[i].transform, b[i].transform);
    EXPECT_EQ(a[i].toWorld, b[i].toWorld);
    EXPECT_EQ(a[i].file, b[i].file);
    EXPECT_EQ(a[i].asset, b[i].asset);
    EXPECT_EQ(a[i].worn, b[i].worn);
    EXPECT_EQ(a[i].morphs, b[i].morphs);
    EXPECT_EQ(a[i].materials, b[i].materials);
    EXPECT_EQ(a[i].choices, b[i].choices);
    EXPECT_EQ(a[i].light, b[i].light);
    EXPECT_EQ(a[i].camera, b[i].camera);
  }
}

}  // namespace

TEST(SceneFile, AFileWrittenAsItWasReadIsTheSameFile) {
  const std::filesystem::path original = writeFile("rich.fvscene", kRichScene);
  const fv::io::SceneFile     read     = readSceneFile(original);
  ASSERT_TRUE(read.ok()) << read.error;
  const std::filesystem::path path    = writeFile("rich again.fvscene", "");
  const auto                  written = fv::io::writeSceneFile(path, saveOf(read));
  ASSERT_TRUE(written) << written.error();

  EXPECT_EQ(jsonOf(path), jsonOf(original));  // every key, in its order, with its value
  const fv::io::SceneFile again = readSceneFile(path);
  ASSERT_TRUE(again.ok()) << again.error;
  expectSameProps(again.props, read.props);
  EXPECT_EQ(again.view, read.view);
  EXPECT_EQ(again.subdivision, read.subdivision);
  EXPECT_EQ(applied(again.look), applied(read.look));
  EXPECT_EQ(applied(again.surroundings), applied(read.surroundings));
  EXPECT_EQ(again.notes, read.notes);
}

TEST(SceneFile, ASaveWritesItsSubdivisionAsTheOldAppDidAndKeepsTheFilesOtherwise) {
  // a new file says the level its figures were made at, as every file the old app saved did
  const std::filesystem::path made = writeFile("subd new.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(made, {.subdivision = 1}));
  EXPECT_EQ(jsonOf(made).at("subdivision"), 1);
  EXPECT_EQ(readSceneFile(made).subdivision, 1);
  // written over one that said another
  const fv::io::SceneFile read = readSceneFile(writeFile("subd old.fvscene", R"({"version": 3, "subdivision": 2})"));
  ASSERT_TRUE(read.ok()) << read.error;
  const std::filesystem::path path = writeFile("subd old again.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, {.original = read.json, .subdivision = 0}));
  EXPECT_EQ(readSceneFile(path).subdivision, 0);
  // none given: the file's stays as it was
  ASSERT_TRUE(fv::io::writeSceneFile(path, {.original = read.json}));
  EXPECT_EQ(readSceneFile(path).subdivision, 2);
}

TEST(SceneFile, WhatChangedIsWrittenOverAndTheRestIsKept) {
  const fv::io::SceneFile read = readSceneFile(writeFile("rich.fvscene", kRichScene));
  ASSERT_TRUE(read.ok()) << read.error;
  fv::io::SceneSave save              = saveOf(read);
  save.stage.look.exposure            = 0.5f;
  save.stage.look.whiteBalanceK       = 5000.0f;
  save.stage.look.liftShadows         = 0.25f;
  save.stage.surroundings.sun.on      = false;
  save.stage.surroundings.ground.fade = 4.5f;
  save.stage.view.eye                 = {0, 1, 5};
  save.stage.view.lens.focalLengthMm  = 85.0f;
  save.props[0].transform.translation = {1, 0, 0};
  save.props[0].transform.setEuler({0, 135, 0});
  save.props[1].visible            = true;
  const std::filesystem::path path = writeFile("rich edited.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));

  const Json before = Json::parse(kRichScene), after = jsonOf(path);
  // what changed
  EXPECT_EQ(after["raster"]["exposure"], 0.5);
  EXPECT_EQ(after["raster"]["whiteBalance"], 5000);
  EXPECT_EQ(after["raster"]["grade"]["warmth"], 0);  // the white balance has it
  EXPECT_EQ(after["raster"]["grade"]["vibrance"], before["raster"]["grade"]["vibrance"]);
  EXPECT_EQ(after["raster"]["groundFade"], 4.5);
  EXPECT_EQ(after["raster"]["localShadows"], 0.25);  // bloom and local exposure's, beside the grade's
  EXPECT_EQ(after["lighting"]["sunEnabled"], false);
  EXPECT_EQ(after["view"]["free"]["position"], Json::parse("[0, 1, 5]"));
  EXPECT_EQ(after["view"]["free"]["lens"]["focalLength"], 85);
  EXPECT_EQ(after["view"]["free"]["lens"]["flash"], 0);  // the lens's own the app doesn't read
  EXPECT_EQ(after["props"][0]["transform"]["t"], Json::parse("[1, 0, 0]"));
  EXPECT_EQ(after["props"][0]["transform"]["e"], Json::parse("[0, 135, 0]"));
  EXPECT_EQ(after["props"][1]["visible"], true);
  // and what didn't, as it was: what the app stands something in for, and what it doesn't read
  for(const char* key : {"toneMap", "groundWater", "look", "bloom", "contrast"})
    EXPECT_EQ(after["raster"][key], before["raster"][key]) << key;
  for(const char* key : {"envSource", "sunTime", "hazeEnabled", "hdri", "sunElevation", "sunShadowSoftness"})
    EXPECT_EQ(after["lighting"][key], before["lighting"][key]) << key;
  EXPECT_EQ(after["render"], before["render"]);
  EXPECT_EQ(after["props"][0]["figure"], before["props"][0]["figure"]);
  EXPECT_EQ(after["props"][0]["source"], before["props"][0]["source"]);
  EXPECT_EQ(after["props"][2], before["props"][2]);
  EXPECT_EQ(after["props"][3], before["props"][3]);

  const fv::io::SceneFile again = readSceneFile(path);
  ASSERT_TRUE(again.ok()) << again.error;
  EXPECT_EQ(again.props[0].transform.eulerDeg, glm::vec3(0, 135, 0));  // as typed, not glm's (180, 45, 180)
  EXPECT_TRUE(again.props[1].visible);
  EXPECT_TRUE(again.props[2].shown);  // its group shown now
  EXPECT_FLOAT_EQ(applied(again.look).exposure, 0.5f);
  EXPECT_FLOAT_EQ(applied(again.look).whiteBalanceK, 5000.0f);
  EXPECT_EQ(again.view, save.stage.view);
}

TEST(SceneFile, ACopyNoRecordHasIsWrittenOverACopyOfTheRecordItWasCopiedFrom) {
  const fv::io::SceneFile read = readSceneFile(writeFile("rich.fvscene", kRichScene));
  ASSERT_TRUE(read.ok()) << read.error;
  fv::io::SceneSave save = saveOf(read);
  // a copy of the figure, named and placed anew, in the world; and one of a record no file has, new
  fv::io::SceneProp copy     = read.props[0];
  copy.id                    = "p:90";
  copy.copyOf                = read.props[0].id;
  copy.name                  = "Copy";
  copy.parent                = "";
  copy.transform.translation = {5, 0, 0};
  copy.keepMaterials         = true;  // not read: its record's stay
  save.props.push_back(copy);
  fv::io::SceneProp orphan = copy;
  orphan.id                = "p:91";
  orphan.copyOf            = "p:404";
  orphan.name              = "Orphan";
  save.props.push_back(orphan);
  const std::filesystem::path path = writeFile("rich copied.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));

  const Json  before = Json::parse(kRichScene), after = jsonOf(path);
  const Json& original = before["props"][0];
  const Json& copied   = after["props"][after["props"].size() - 2];
  EXPECT_EQ(copied["id"], "p:90");
  EXPECT_EQ(copied["name"], "Copy");
  EXPECT_EQ(copied["transform"]["t"], Json::parse("[5, 0, 0]"));
  // the rest of it as the record it was copied from has it: its source, its figure (worn, pose, dials,
  // presets) and what this app doesn't read
  for(const auto& [key, value] : original.items())
    if(key != "id" && key != "name" && key != "transform" && key != "parent" && key != "bone")
      EXPECT_EQ(copied[key], value) << key;
  EXPECT_EQ(after["props"][0], before["props"][0]);  // the original as it was
  const Json& made = after["props"][after["props"].size() - 1];
  EXPECT_EQ(made["id"], "p:91");
  EXPECT_FALSE(made.contains("figure") && made["figure"].contains("worn"));  // a new record: what the save holds alone
}

TEST(SceneFile, AFiguresDialsAreWrittenAsTheOldAppWroteThemWhereTheyChanged) {
  const fv::io::SceneFile read = readSceneFile(writeFile("rich.fvscene", kRichScene));
  ASSERT_TRUE(read.ok()) << read.error;
  ASSERT_EQ(read.props[0].kind, fv::io::SceneProp::Kind::Daz);
  EXPECT_EQ(read.props[0].morphs, (std::vector<std::pair<std::string, float>>{{"Smile", 0.5f}}));
  // changed: in place of the record's, each to five places, the rest of its figure as it was
  fv::io::SceneSave save           = saveOf(read);
  save.props[0].morphs             = {{"Addy Florence Sultry", 0.1234567f}, {"fv_shape_waist", -0.5f}};
  save.props[0].writesMorphs       = true;
  const std::filesystem::path path = writeFile("rich dialled.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));
  const Json before = Json::parse(kRichScene), after = jsonOf(path);
  EXPECT_EQ(after["props"][0]["figure"]["morphs"], Json::parse(R"({"Addy Florence Sultry": 0.12346, "fv_shape_waist": -0.5})"));
  for(const char* key : {"worn", "pose", "materials", "materialPresets", "physics"})
    EXPECT_EQ(after["props"][0]["figure"][key], before["props"][0]["figure"][key]) << key;
  const fv::io::SceneFile again = readSceneFile(path);
  ASSERT_TRUE(again.ok()) << again.error;
  ASSERT_EQ(again.props[0].morphs.size(), 2u);
  EXPECT_EQ(again.props[0].morphs[0].first, "Addy Florence Sultry");
  EXPECT_FLOAT_EQ(again.props[0].morphs[0].second, 0.12346f);

  // not changed: the record's as they were, whatever the save holds
  fv::io::SceneSave kept = saveOf(read);
  kept.props[0].morphs   = {};
  ASSERT_TRUE(fv::io::writeSceneFile(path, kept));
  EXPECT_EQ(jsonOf(path)["props"][0]["figure"], before["props"][0]["figure"]);

  // a figure no file had yet holds its dials in a figure of its own; one with none, none
  fv::io::SceneSave fresh;
  fresh.props.push_back({.id           = "p:1",
                         .kind         = fv::io::SceneProp::Kind::Daz,
                         .kindName     = "character",
                         .name         = "Leyla 9",
                         .asset        = "People/Leyla 9.duf",
                         .morphs       = {{"Long-0x1", 0.25f}},
                         .writesMorphs = true});
  fresh.props.push_back(
      {.id = "p:2", .kind = fv::io::SceneProp::Kind::Daz, .kindName = "character", .name = "Bare", .asset = "People/Bare.duf", .writesMorphs = true});
  ASSERT_TRUE(fv::io::writeSceneFile(path, fresh));
  const Json made = jsonOf(path);
  EXPECT_EQ(made["props"][0]["figure"]["morphs"], Json::parse(R"({"Long-0x1": 0.25})"));
  EXPECT_FALSE(made["props"][1].contains("figure"));
  const fv::io::SceneFile freshRead = readSceneFile(path);
  ASSERT_TRUE(freshRead.ok()) << freshRead.error;
  EXPECT_EQ(freshRead.props[0].morphs, (std::vector<std::pair<std::string, float>>{{"Long-0x1", 0.25f}}));
}

TEST(SceneFile, AFiguresPoseIsWrittenAsTheOldAppWroteItAndWhatIsntReadStays) {
  // the record's morphs with a value that isn't a number, and a pose with an entry this app doesn't read
  std::string scene = kRichScene;
  scene.replace(scene.find(R"("morphs": {"Smile": 0.5}, "pose": [])"),
                std::string_view(R"("morphs": {"Smile": 0.5}, "pose": [])").size(),
                R"("morphs": {"Smile": 0.5, "Odd": "x"}, "pose": [{"bone": "head", "kind": "squash", "axis": "x", "value": 1}])");
  const fv::io::SceneFile read = readSceneFile(writeFile("posed.fvscene", scene));
  ASSERT_TRUE(read.ok()) << read.error;
  using Pose                       = fv::io::SceneProp::PoseValue;
  fv::io::SceneSave save           = saveOf(read);
  save.props[0].morphs             = {{"Smile", 0.25f}};
  save.props[0].writesMorphs       = true;
  save.props[0].pose               = {{"Genesis9", Pose::Kind::Scale, fv::io::SceneProp::kGeneralScaleAxis, 1.0512345f},
                                      {"l_forearm", Pose::Kind::Rotation, 1, -20.0f}};
  save.props[0].writesPose         = true;
  const std::filesystem::path path = writeFile("posed saved.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));
  const Json figure = jsonOf(path)["props"][0]["figure"];
  EXPECT_EQ(figure["morphs"], Json::parse(R"({"Odd": "x", "Smile": 0.25})"));
  EXPECT_EQ(figure["pose"], Json::parse(R"([{"bone": "head", "kind": "squash", "axis": "x", "value": 1},
    {"bone": "Genesis9", "kind": "scale", "axis": "general", "value": 1.05123},
    {"bone": "l_forearm", "kind": "rotation", "axis": "y", "value": -20}])"));
  const fv::io::SceneFile again = readSceneFile(path);
  ASSERT_TRUE(again.ok()) << again.error;
  ASSERT_EQ(again.props[0].pose.size(), 2u);
  EXPECT_EQ(again.props[0].pose[0].axis, fv::io::SceneProp::kGeneralScaleAxis);
  EXPECT_FLOAT_EQ(again.props[0].pose[0].value, 1.05123f);
  EXPECT_EQ(again.props[0].pose[1], (Pose{"l_forearm", Pose::Kind::Rotation, 1, -20.0f}));

  // a figure no file had yet holds its pose in a figure of its own
  fv::io::SceneSave fresh;
  fresh.props.push_back({.id         = "p:1",
                         .kind       = fv::io::SceneProp::Kind::Daz,
                         .kindName   = "character",
                         .name       = "Leyla 9",
                         .asset      = "People/Leyla 9.duf",
                         .pose       = {{"Genesis9", Pose::Kind::Translation, 0, 2.5f}},
                         .writesPose = true});
  ASSERT_TRUE(fv::io::writeSceneFile(path, fresh));
  EXPECT_EQ(jsonOf(path)["props"][0]["figure"]["pose"],
            Json::parse(R"([{"bone": "Genesis9", "kind": "translation", "axis": "x", "value": 2.5}])"));
}

TEST(SceneFile, ANewFileHoldsItsPropsAndTheWholeStage) {
  const std::filesystem::path model = writeFile("new chair.glb", "glTF");
  const std::filesystem::path sky   = writeFile("new sky.hdr", "HDR");
  fv::io::SceneSave           save;
  fv::scene::Stage&           stage = save.stage;
  stage.view                        = {.eye = {0.5f, 1.6f, 3.0f}, .target = {0, 1, 0}};
  stage.view.lens                   = {.focalLengthMm    = 50.0f,
                                       .depthOfField     = true,
                                       .fStop            = 4.0f,
                                       .focus            = fv::scene::Lens::Focus::Distance,
                                       .focusDistanceM   = 2.5f,
                                       .blades           = 6,
                                       .bladeRotationDeg = 10.0f};
  stage.look                        = {.toneMap       = Look::ToneMap::Aces,
                                       .exposure      = 0.75f,
                                       .whiteBalanceK = 5600.0f,
                                       .tint          = 0.01f,
                                       .contrast      = 1.2f,
                                       .saturation    = 0.9f,
                                       .vibrance      = 0.3f,
                                       .vignette      = 0.2f};
  Environment& environment          = stage.surroundings.environment;
  environment.source                = Environment::Source::Image;
  environment.image                 = sky;
  environment.intensity             = 1.5f;
  environment.rotationDeg           = -30.0f;
  environment.plainColor            = fv::scene::linearFromSrgb(0x123456);
  environment.background            = Environment::Background::Color;
  environment.blur                  = 0.5f;
  environment.backgroundColor       = fv::scene::linearFromSrgb(0xabcdef);
  stage.surroundings.sun            = {.on           = false,
                                       .intensity    = 3.0f,
                                       .azimuthDeg   = -45.0f,
                                       .elevationDeg = 20.0f,
                                       .color        = fv::scene::linearFromSrgb(0xffeedd),
                                       .softness     = 133.33333f};
  stage.surroundings.ground = {.mode = Ground::Mode::Off, .color = fv::scene::linearFromSrgb(0x404040), .roughness = 0.3f, .fade = 0.0f};
  // the physical sky's clock follows the sun's height, as the session keeps it (scene_sky_test.cpp)
  stage.surroundings.sky.hour = fv::scene::followElevation(stage.surroundings.sun, stage.surroundings.sky);
  using Kind                  = fv::io::SceneProp::Kind;
  save.props.push_back({.id = "p:1", .kind = Kind::Group, .kindName = "group", .name = "Rig 100%"});
  save.props.push_back(
      {.id = "p:2", .parent = "p:1", .kind = Kind::Model, .kindName = "model", .name = "chair", .visible = false, .file = model});
  // a DAZ prop added from the library, by its library path; "prop" is one of the app's DAZ kinds
  save.props.push_back({.id = "p:3", .kind = Kind::Daz, .kindName = "prop", .name = "Box", .asset = "Props/My Box!.duf"});
  save.props[0].transform.translation = {0, 0, -1};
  save.props[1].transform.setEuler({10, 20, 30});
  save.props[1].transform.scale    = glm::vec3(0.5f);
  const std::filesystem::path path = writeFile("new.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));

  const fv::io::SceneFile file = readSceneFile(path);
  ASSERT_TRUE(file.ok()) << file.error;
  EXPECT_TRUE(file.notes.empty()) << notesOf(file);
  EXPECT_EQ(jsonOf(path)["version"], 3);
  EXPECT_EQ(file.view, stage.view);
  EXPECT_EQ(applied(file.look), stage.look);
  EXPECT_EQ(applied(file.surroundings), stage.surroundings);
  ASSERT_EQ(file.props.size(), 3u);
  EXPECT_EQ(file.props[2].kind, Kind::Daz);
  EXPECT_EQ(file.props[2].asset, "Props/My Box!.duf");
  EXPECT_EQ(file.props[0].name, "Rig 100%");
  EXPECT_EQ(file.props[0].kind, Kind::Group);
  EXPECT_EQ(file.props[1].parent, "p:1");
  EXPECT_EQ(file.props[1].kindName, "model");
  EXPECT_EQ(file.props[1].file, model);
  EXPECT_FALSE(file.props[1].visible);
  EXPECT_EQ(file.props[1].transform.eulerDeg, glm::vec3(10, 20, 30));
  EXPECT_NEAR(std::abs(glm::dot(file.props[1].transform.rotation, save.props[1].transform.rotation)), 1.0f, 1e-6f);
  EXPECT_EQ(file.props[1].transform.scale, glm::vec3(0.5f));
  EXPECT_NEAR(glm::distance(glm::vec3(file.props[1].toWorld[3]), glm::vec3(0, 0, -1)), 0.0f, 1e-6f);
  // its numbers as the app wrote them: whole ones whole, the rest as short as they read back
  const std::string text = [&] {
    std::ifstream     in(path, std::ios::binary);
    std::stringstream all;
    all << in.rdbuf();
    return all.str();
  }();
  EXPECT_NE(text.find(R"("exposure": 0.75)"), std::string::npos) << text;
  EXPECT_NE(text.find(R"("focalLength": 50,)"), std::string::npos) << text;
  EXPECT_NE(text.find(R"("sunShadowSoftness": 133.33333)"), std::string::npos) << text;
}

TEST(SceneFile, APropsAnglesAreTheFilesWhereTheyAreItsTurn) {
  const auto file = readSceneFile(writeFile("angles.fvscene", R"({"version": 3, "props": [
    {"id": "p:1", "kind": "group", "name": "a", "transform": {"r": [0, 0.9238795, 0, 0.3826834], "e": [0, 135, 0]}},
    {"id": "p:2", "kind": "group", "name": "b", "transform": {"r": [0, 0.9238795, 0, 0.3826834], "e": [0, 10, 0]}},
    {"id": "p:3", "kind": "group", "name": "c", "transform": {"r": [0, 0.9238795, 0, 0.3826834]}}]})"));
  ASSERT_TRUE(file.ok()) << file.error;
  EXPECT_EQ(file.props[0].transform.eulerDeg, glm::vec3(0, 135, 0));
  // angles that aren't its turn, or none: worked out from it
  for(const size_t i : {1, 2})
    EXPECT_NEAR(glm::distance(glm::quat(glm::radians(file.props[i].transform.eulerDeg)) * glm::vec3(1, 0, 0),
                              file.props[i].transform.rotation * glm::vec3(1, 0, 0)),
                0.0f, 1e-5f);
}

TEST(SceneFile, TheFloorsColourRoughnessAndFadeAreRead) {
  const auto file = readSceneFile(writeFile("floor.fvscene", R"({"version": 3,
    "raster": {"ground": "floor", "groundColor": "#336699", "groundRoughness": 0.4, "groundFade": 0, "groundRoughnessX": 2}})"));
  ASSERT_TRUE(file.ok()) << file.error;
  const Ground ground = applied(file.surroundings).ground;
  EXPECT_EQ(ground.color, fv::scene::linearFromSrgb(0x336699));
  EXPECT_FLOAT_EQ(ground.roughness, 0.4f);
  EXPECT_FLOAT_EQ(ground.fade, 0.0f);
}

TEST(SceneFile, AFileThatCantBeWrittenIsLeftAsItWas) {
  const std::filesystem::path path = writeFile("kept.fvscene", "as it was");
  std::filesystem::create_directories(path.string() + ".saving");  // in the way of what it writes first
  const auto written = fv::io::writeSceneFile(path, {});
  EXPECT_FALSE(written);
  std::ifstream in(path, std::ios::binary);
  std::string   text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  EXPECT_EQ(text, "as it was");
  std::filesystem::remove(path.string() + ".saving");
}

TEST(SceneFile, TheSkyTheWeatherAndTheBackdropAreWrittenIntoTheirRecordsAndReadBack) {
  // the lighting record holds the sky's and the weather's keys, the raster the ground's water, and the
  // backdrop its own record (no raster keys of it), each written over what was read without the others'
  fv::io::SceneSave save;
  fv::scene::Stage& stage                = save.stage;
  stage.surroundings.environment.source  = Environment::Source::Sky;
  stage.surroundings.sky.clouds.coverage = 0.6f;
  stage.surroundings.haze.on             = true;
  stage.surroundings.haze.visibilityM    = 400.0f;
  stage.surroundings.rain.on             = true;
  stage.surroundings.ground.mode         = Ground::Mode::Water;
  stage.surroundings.ground.depthM       = 0.4f;
  stage.backdrop.kind                    = fv::scene::Backdrop::Kind::Planet;
  stage.backdrop.wind                    = 20.0;
  stage.backdrop.bodies.push_back({.azimuthDeg = 40.0});
  const std::filesystem::path path = writeFile("sky world.fvscene", "");
  ASSERT_TRUE(fv::io::writeSceneFile(path, save));
  const auto json = jsonOf(path);
  ASSERT_TRUE(json.contains("lighting") && json.contains("backdrop"));
  EXPECT_EQ(json["lighting"]["envSource"], "sky");
  EXPECT_TRUE(json["lighting"].contains("cloudCoverage"));
  EXPECT_EQ(json["lighting"]["hazeEnabled"], true);
  EXPECT_EQ(json["lighting"]["rainEnabled"], true);
  EXPECT_EQ(json["backdrop"]["kind"], "planet");
  EXPECT_FALSE(json.contains("raster") && json["raster"].contains("backdrop"));

  const fv::io::SceneFile read = readSceneFile(path);
  ASSERT_TRUE(read.ok()) << read.error;
  const Surroundings back = applied(read.surroundings);
  EXPECT_EQ(back.environment.source, Environment::Source::Sky);
  EXPECT_EQ(back.sky.clouds.coverage, 0.6f);
  EXPECT_EQ(back.haze, stage.surroundings.haze);
  EXPECT_EQ(back.rain, stage.surroundings.rain);
  EXPECT_EQ(back.ground.mode, Ground::Mode::Water);
  EXPECT_EQ(read.backdrop, stage.backdrop.held());

  // the haze edited alone: the rest of the lighting and the backdrop as they were written
  fv::io::SceneSave again                   = saveOf(read);
  again.stage.surroundings.haze.visibilityM = 900.0f;
  ASSERT_TRUE(fv::io::writeSceneFile(path, again));
  const fv::io::SceneFile edited = readSceneFile(path);
  EXPECT_EQ(applied(edited.surroundings).haze.visibilityM, 900.0f);
  EXPECT_EQ(applied(edited.surroundings).sky.clouds.coverage, 0.6f);
  EXPECT_EQ(edited.backdrop, read.backdrop);
  EXPECT_EQ(jsonOf(path)["backdrop"], json["backdrop"]);
}
