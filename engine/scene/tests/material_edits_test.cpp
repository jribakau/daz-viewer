#include "engine/scene/material_edits.hpp"

#include <gtest/gtest.h>

using fv::scene::applyEdits;
using fv::scene::EditValue;
using fv::scene::Material;
using fv::scene::MaterialEdits;
namespace edit = fv::scene::edit;

TEST(MaterialEdits, AValueIsTakenWithinItsRangeAndNoneTakesItOff) {
  MaterialEdits edits;
  EXPECT_TRUE(edits.set(edit::kRoughness, EditValue(7.0f)).empty());
  EXPECT_EQ(edits.number(edit::kRoughness), 1.0f);  // the old renderer's clamp
  EXPECT_TRUE(edits.set(edit::kNormalStrength, EditValue(2.5f)).empty());
  EXPECT_EQ(edits.number(edit::kNormalStrength), 2.5f);  // its range reaches 3
  EXPECT_TRUE(edits.set(edit::kScatterScale, EditValue(0.0f)).empty());
  EXPECT_EQ(edits.number(edit::kScatterScale), 0.1f);
  EXPECT_TRUE(edits.set(edit::kColor, EditValue(glm::vec3(2, 0.5f, -1))).empty());
  EXPECT_EQ(edits.color(edit::kColor), glm::vec3(1, 0.5f, 0));
  EXPECT_TRUE(edits.set(edit::kRoughness, std::nullopt).empty());
  EXPECT_FALSE(edits.has(edit::kRoughness));
  EXPECT_EQ(edits.values().size(), 3u);
}

TEST(MaterialEdits, WhatIsntOneOfItsValuesIsRefusedAndChangesNothing) {
  MaterialEdits edits;
  EXPECT_FALSE(edits.set("wetness", EditValue(1.0f)).empty());
  EXPECT_FALSE(edits.set(edit::kRoughness, EditValue(std::string("rough"))).empty());
  EXPECT_FALSE(edits.set(edit::kRoughness, EditValue(std::nanf(""))).empty());
  EXPECT_FALSE(edits.set(edit::kAlphaMode, EditValue(std::string("dither"))).empty());
  EXPECT_FALSE(edits.set(edit::kMetal, EditValue(std::string("unobtainium"))).empty());
  EXPECT_FALSE(edits.set(edit::kFabric, EditValue(std::string("tweed"))).empty());
  EXPECT_FALSE(edits.set(edit::kDoubleSided, EditValue(1.0f)).empty());
  // a map out of the library: a drive, a share, a climb, a layered image
  for(const char* path : {"C:/Users/me/x.png", "//server/x.png", "/Runtime/../../x.png", "layered:/data/x.dsf#y"})
    EXPECT_FALSE(edits.set(edit::kBaseMap, EditValue(std::string(path))).empty()) << path;
  EXPECT_TRUE(edits.empty());
  // what is one: a metal, none, a map as the library has it, its slash put on and its backslashes turned
  EXPECT_TRUE(edits.set(edit::kMetal, EditValue(std::string("gold"))).empty());
  EXPECT_TRUE(edits.set(edit::kFabric, EditValue(std::string())).empty());
  EXPECT_TRUE(edits.set(edit::kBaseMap, EditValue(std::string("Runtime\\Textures\\My Shop\\cloth.png"))).empty());
  EXPECT_EQ(edits.text(edit::kBaseMap), "/Runtime/Textures/My Shop/cloth.png");
}

TEST(MaterialEdits, TheDrawnOnesGoOverTheMaterial) {
  Material material{.baseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f), .metallic = 0.0f, .roughness = 0.6f};
  material.normalTexture.image    = 2;
  material.baseColorTexture.image = 1;
  fv::scene::setEmission(material, glm::vec3(1, 0.5f, 0), 4.0f);
  MaterialEdits edits;
  for(const auto& [key, value] :
      std::initializer_list<std::pair<std::string_view, EditValue>>{{edit::kRoughness, 0.2f},
                                                                    {edit::kMetalness, 1.0f},
                                                                    {edit::kOpacity, 0.5f},
                                                                    {edit::kNormalStrength, 2.0f},
                                                                    {edit::kClearcoat, 0.8f},
                                                                    {edit::kClearcoatRoughness, 0.05f},
                                                                    {edit::kEmissiveIntensity, 8.0f},
                                                                    {edit::kMetal, std::string("gold")},
                                                                    {edit::kUvScaleU, 2.0f},
                                                                    {edit::kUvRotation, 90.0f}})
    ASSERT_TRUE(edits.set(key, value).empty()) << key;
  applyEdits(material, edits);
  EXPECT_FLOAT_EQ(material.roughness, 0.2f);
  EXPECT_FLOAT_EQ(material.metallic, 1.0f);
  // seen through at its opacity; the metal's colour doesn't replace a map's
  EXPECT_EQ(material.baseColor, glm::vec4(0.5f, 0.5f, 0.5f, 0.5f));
  EXPECT_EQ(material.alpha, Material::Alpha::Blend);
  EXPECT_FLOAT_EQ(material.normalScale, 2.0f);
  EXPECT_FLOAT_EQ(material.specular2, 0.8f);
  EXPECT_FLOAT_EQ(material.specular2Roughness, 0.05f);
  // its own colour at the intensity edited: 4, 2, 0 is 1, 0.5, 0 at 4
  EXPECT_EQ(material.emissive, glm::vec3(8, 4, 0));
  for(const auto* texture : material.textures()) {
    EXPECT_EQ(texture->scale, glm::vec2(2, 1));
    EXPECT_FLOAT_EQ(texture->rotation, glm::radians(90.0f));
  }

  // with no map, the metal's colour; an alpha mode edited has the last word over the opacity's
  Material plain;
  ASSERT_TRUE(edits.set(edit::kAlphaMode, EditValue(std::string("cutout"))).empty());
  applyEdits(plain, edits);
  EXPECT_EQ(glm::vec3(plain.baseColor), fv::scene::findMetal("gold")->f0);
  EXPECT_EQ(plain.alpha, Material::Alpha::Mask);
  EXPECT_FLOAT_EQ(plain.normalScale, 1.0f);  // no map to strengthen
}

TEST(MaterialEdits, EachMaterialsKeyIsItsNameAndTheNthOfANameItsNumber) {
  const std::vector<Material> materials = {{.name = "Body"}, {.name = "Lips"}, {.name = "Body"}, {.name = ""}, {.name = "Body"}};
  EXPECT_EQ(fv::scene::materialKeys(materials), (std::vector<std::string>{"Body", "Lips", "Body#1", "Material-3", "Body#2"}));
  const std::vector<std::string> names = {"Body", "Lips", "Body", "", "Body"};
  EXPECT_EQ(fv::scene::nameKeys(names), fv::scene::materialKeys(materials));
}

TEST(MaterialEdits, ALightSplitsIntoItsOwnColourAndStrength) {
  // a glTF's emissiveFactor 0.5 grey at KHR_materials_emissive_strength 4: the old app's #bcbcbc at 4
  Material gltf;
  fv::scene::setEmission(gltf, glm::vec3(0.5f), 4.0f);
  EXPECT_EQ(gltf.emissive, glm::vec3(2.0f));
  const auto own = fv::scene::splitEmissive(gltf);
  EXPECT_EQ(own.color, glm::vec3(0.5f));
  EXPECT_FLOAT_EQ(own.intensity, 4.0f);
  // a colour past 1 stops there, its excess the strength's (a warm DAZ emitter's red)
  Material warm;
  fv::scene::setEmission(warm, glm::vec3(2, 1, 0), 3.0f);
  EXPECT_EQ(fv::scene::splitEmissive(warm).color, glm::vec3(1, 0.5f, 0));
  EXPECT_FLOAT_EQ(fv::scene::splitEmissive(warm).intensity, 6.0f);
  EXPECT_EQ(warm.emissive, glm::vec3(6, 3, 0));
  // a file's emissive alone keeps the material's strength, its intensity alone its colour
  MaterialEdits edits;
  ASSERT_TRUE(edits.set(edit::kEmissive, EditValue(glm::vec3(1, 0, 0))).empty());
  Material red = gltf;
  applyEdits(red, edits);
  EXPECT_EQ(red.emissive, glm::vec3(4, 0, 0));
  ASSERT_TRUE(edits.set(edit::kEmissive, std::nullopt).empty());
  ASSERT_TRUE(edits.set(edit::kEmissiveIntensity, EditValue(8.0f)).empty());
  Material brighter = gltf;
  applyEdits(brighter, edits);
  EXPECT_EQ(brighter.emissive, glm::vec3(4.0f));
  EXPECT_FLOAT_EQ(fv::scene::splitEmissive(brighter).intensity, 8.0f);
  // nothing given off: black, at 1
  EXPECT_EQ(fv::scene::splitEmissive(Material{}).color, glm::vec3(0.0f));
  EXPECT_FLOAT_EQ(fv::scene::splitEmissive(Material{}).intensity, 1.0f);
}
