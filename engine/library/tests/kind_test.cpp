#include "engine/library/kind.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using fv::library::classify;
using fv::library::Kind;
using fv::library::KindFacts;

namespace {
Kind byType(std::string_view path, std::string_view contentType, std::vector<std::string> categories = {}) {
  return classify({.path = path, .contentType = contentType, .categories = categories});
}
Kind declared(std::string_view path, std::string_view type) {
  return classify({.path = path, .declaredType = type});
}
Kind byFolder(std::string_view path) {
  return classify({.path = path});
}
}  // namespace

TEST(LibraryKind, AProductsContentTypeSaysWhatAFileIs) {
  EXPECT_EQ(byType("People/Genesis 9/Characters/Claire.duf", "Actor/Character"), Kind::Figure);
  EXPECT_EQ(byType("People/Genesis 9/Genesis 9.duf", "Actor"), Kind::Figure);
  EXPECT_EQ(byType("Animals/Horse/Horse.duf", "Actor"), Kind::Prop);  // a creature outside People
  EXPECT_EQ(byType("Scene Builder/Room/Room.duf", "Actor"), Kind::Set);
  EXPECT_EQ(byType("People/Genesis 9/Clothing/Bow/Coat.duf", "Follower/Wardrobe/Outerwear/Top"), Kind::Wardrobe);
  EXPECT_EQ(byType("People/Genesis 9/Hair/Buns/Buns.duf", "Follower/Hair"), Kind::Hair);
  EXPECT_EQ(byType("People/Genesis 9/Hair/Buns/Cap.duf", "Follower/Wardrobe", {"/Default/Hair"}), Kind::Hair);
  EXPECT_EQ(byType("People/Genesis 9/Anatomy/Brows.duf", "Follower/Attachment/Head/Forehead/Eyebrows"), Kind::Wardrobe);
  EXPECT_EQ(byType("People/Genesis 9/Poses/Sit.duf", "Preset/Pose"), Kind::Pose);
  EXPECT_EQ(byType("People/Genesis 9/Poses/Walk.duf", "Preset/Animation/aniBlock"), Kind::Pose);
  EXPECT_EQ(byType("People/Genesis 9/Morphs/Tall.duf", "Preset/Morph/Apply"), Kind::Shape);
  EXPECT_EQ(byType("People/Genesis 9/Morphs/Tall Remove.duf", "Preset/Morph/Remove"), Kind::Utility);
  EXPECT_EQ(byType("People/Genesis 9/Hair/Buns/Materials/Auburn.duf", "Preset/Materials/Hierarchical/MDL"), Kind::Material);
  EXPECT_EQ(byType("Shader Presets/Iray/Uber.duf", "Preset/Shader/MDL"), Kind::Material);
  EXPECT_EQ(byType("Props/Chair.duf", "Prop/Arm/Right/Hand"), Kind::Prop);
  EXPECT_EQ(byType("Environments/Room/Room.duf", "Set"), Kind::Set);
  EXPECT_EQ(byType("Environments/Room/Room Lit.duf", "Scene"), Kind::Set);
  EXPECT_EQ(byType("People/Genesis 9/Clothing/Bow/!Outfit.duf", "Scene/Subset"), Kind::Wardrobe);
  EXPECT_EQ(byType("Light Presets/Studio.duf", "Preset/Light"), Kind::Light);
  EXPECT_EQ(byType("Camera Presets/Close.duf", "Preset/Camera"), Kind::Camera);
  EXPECT_EQ(byType("Render Presets/Fast.duf", "Preset/Render-Settings"), Kind::Render);
  EXPECT_EQ(byType("Scripts/Tool.dsa", "Script/Utility"), Kind::Utility);
  EXPECT_EQ(byType("People/Genesis 9/Clothing/Bow/Sim.duf", "Preset/Simulation-Settings"), Kind::Utility);
  // a type it doesn't know: its folders say
  EXPECT_EQ(byType("Props/Box.duf", "Something/New"), Kind::Prop);
}

TEST(LibraryKind, AFileNoProductTypesIsWhatItDeclaresItself) {
  EXPECT_EQ(declared("People/Genesis 9/Characters/Claire.duf", "character"), Kind::Figure);
  EXPECT_EQ(declared("People/Genesis 9/Clothing/V/Boot.duf", "wearable"), Kind::Wardrobe);
  EXPECT_EQ(declared("People/Genesis 9/Hair/V/Long.duf", "wearable"), Kind::Hair);
  EXPECT_EQ(declared("People/Genesis 9/Genesis 9.duf", "figure"), Kind::Figure);
  EXPECT_EQ(declared("People/Genesis 9/Clothing/V/Skirt.duf", "figure"), Kind::Wardrobe);
  EXPECT_EQ(declared("Props/Loose/Chair.duf", "prop"), Kind::Prop);
  EXPECT_EQ(declared("Props/Loose/Pose.duf", "preset_pose"), Kind::Pose);
  EXPECT_EQ(declared("Light Presets/Alchemy Chasm/Light.duf", "preset_light"), Kind::Light);
  EXPECT_EQ(declared("Light Presets/Studio/Rig.duf", "scene_subset"), Kind::Light);
  EXPECT_EQ(declared("Environments/Room/Room.duf", "scene_subset"), Kind::Set);
  EXPECT_EQ(declared("Props/Car/Lights/Gauges On.dsa", "preset_material"), Kind::Material);
  EXPECT_EQ(declared("Shader Presets/Glass.duf", "preset_shader"), Kind::Material);
  EXPECT_EQ(declared("Render Settings/Fast.duf", "preset_render_settings"), Kind::Render);
  EXPECT_EQ(declared("People/Genesis 9/Clothing/V/Drape.duf", "preset_simulation_settings"), Kind::Utility);
}

TEST(LibraryKind, AFileNothingDescribesIsSortedByItsFolders) {
  EXPECT_EQ(byFolder("People/Genesis 9/Characters/Claire.duf"), Kind::Figure);
  EXPECT_EQ(byFolder("People/Genesis 9/Hair/V/Long.duf"), Kind::Hair);
  EXPECT_EQ(byFolder("People/Genesis 9/Clothing/V/Boot.duf"), Kind::Wardrobe);
  EXPECT_EQ(byFolder("People/Genesis 9/Clothing/V/Iray Materials/Red.duf"), Kind::Material);
  EXPECT_EQ(byFolder("People/Genesis 9/Clothing/V/Boot Colors/Red.duf"), Kind::Material);
  EXPECT_EQ(byFolder("People/Genesis 9/Poses/V/Sit.duf"), Kind::Pose);
  EXPECT_EQ(byFolder("Poses/V/Sit.duf"), Kind::Pose);
  EXPECT_EQ(byFolder("Vehicles/Car/Car.duf"), Kind::Prop);
  EXPECT_EQ(byFolder("Environments/Room/Room.duf"), Kind::Set);
  EXPECT_EQ(byFolder("Light Presets/Studio.duf"), Kind::Light);
  EXPECT_EQ(byFolder("Camera Presets/Close.duf"), Kind::Camera);
  EXPECT_EQ(byFolder("Render Settings/Fast.duf"), Kind::Render);
  EXPECT_EQ(byFolder("Scripts/Tool.duf"), Kind::Utility);
  EXPECT_EQ(byFolder("Somewhere/Else.duf"), Kind::Other);
  EXPECT_EQ(byFolder("Else.duf"), Kind::Other);
}

TEST(LibraryKind, AReadmeIsAUtilityWhateverItsProductSays) {
  EXPECT_EQ(byType("People/Genesis 9/Clothing/Bow/!ReadMe.duf", "Prop"), Kind::Utility);
  EXPECT_EQ(byFolder("Props/Box/Box Documentation.duf"), Kind::Utility);
}

TEST(LibraryKind, AFigureAPropASetAndALightAreAddedToTheSceneAndTheRestGoOnOne) {
  using fv::library::addsToScene;
  EXPECT_TRUE(addsToScene(Kind::Figure));
  EXPECT_TRUE(addsToScene(Kind::Prop));
  EXPECT_TRUE(addsToScene(Kind::Set));
  EXPECT_TRUE(addsToScene(Kind::Light));
  EXPECT_FALSE(addsToScene(Kind::Wardrobe));
  EXPECT_FALSE(addsToScene(Kind::Hair));
  EXPECT_FALSE(addsToScene(Kind::Pose));
  EXPECT_FALSE(addsToScene(Kind::Material));
  for(size_t k = 0; k < fv::library::kKindCount; ++k)
    EXPECT_FALSE(fv::library::kindLabel(Kind(k)).empty());
}
