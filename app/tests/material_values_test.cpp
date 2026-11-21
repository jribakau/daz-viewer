#include "app/material_values.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>

using fv::app::SurfaceView;
using fv::app::ValueSection;
using fv::scene::EditValue;
namespace edit = fv::scene::edit;

namespace {
// The keys of a section's rows for `surfaces`
std::vector<std::string_view> keysOf(std::span<const SurfaceView> surfaces, ValueSection section) {
  std::vector<std::string_view> out;
  for(const fv::app::ValueDef* def : fv::app::rowsOf(surfaces, section))
    out.push_back(def->key);
  return out;
}
}  // namespace

TEST(MaterialValues, ARowShowsWhereItCanMatterOrWhereItIsEdited) {
  const fv::scene::Material      plain{.metallic = 0.0f, .roughness = 0.5f};
  const fv::scene::MaterialEdits none;
  const fv::scene::SurfaceFacts  skin{.kind = fv::scene::SurfaceKind::Skin, .body = true};
  const SurfaceView              face{.material = &plain, .edits = &none, .facts = &skin, .daz = true};
  const std::vector<SurfaceView> one = {face};
  // skin isn't metal; its bump and sheen aren't drawn, so they show only once edited
  const auto surface = keysOf(one, ValueSection::Surface);
  EXPECT_TRUE(std::ranges::contains(surface, edit::kColor));
  EXPECT_FALSE(std::ranges::contains(surface, edit::kMetalness));
  EXPECT_FALSE(std::ranges::contains(surface, edit::kBumpStrength));
  EXPECT_TRUE(std::ranges::contains(keysOf(one, ValueSection::Maps), edit::kUvScaleU));  // a DAZ surface's tiling
  EXPECT_FALSE(std::ranges::contains(keysOf(one, ValueSection::Glow), edit::kEmissiveIntensity));  // no light to scale

  fv::scene::MaterialEdits bumped;
  ASSERT_TRUE(bumped.set(edit::kBumpStrength, EditValue(1.5f)).empty());
  const std::vector<SurfaceView> edited = {{.material = &plain, .edits = &bumped, .facts = &skin, .daz = true}};
  EXPECT_TRUE(std::ranges::contains(keysOf(edited, ValueSection::Surface), edit::kBumpStrength));
  EXPECT_NE(fv::app::tipOf(*fv::app::findValueDef(edit::kBumpStrength), edited).find("doesn't draw"), std::string::npos);
}

TEST(MaterialValues, AValueIsItsEditElseWhatItsMaterialDraws) {
  fv::scene::Material material{.baseColor = glm::vec4(0.2f, 0.4f, 0.6f, 0.5f), .roughness = 0.7f};
  material.emissive = glm::vec3(10, 5, 0);
  material.alpha    = fv::scene::Material::Alpha::Mask;
  fv::scene::MaterialEdits edits;
  ASSERT_TRUE(edits.set(edit::kRoughness, EditValue(0.2f)).empty());
  const SurfaceView surface{.material = &material, .edits = &edits};
  EXPECT_FLOAT_EQ(float(fv::app::numberOf(surface, edit::kRoughness)), 0.2f);
  EXPECT_FLOAT_EQ(float(fv::app::numberOf(surface, edit::kOpacity)), 0.5f);
  EXPECT_FLOAT_EQ(float(fv::app::numberOf(surface, edit::kEmissiveIntensity)), 10.0f);
  EXPECT_EQ(std::get<glm::vec3>(fv::app::valueOf(surface, edit::kEmissive)), glm::vec3(1, 0.5f, 0));
  EXPECT_EQ(std::get<std::string>(fv::app::valueOf(surface, edit::kAlphaMode)), "cutout");
  EXPECT_FLOAT_EQ(float(fv::app::numberOf(surface, edit::kUvScaleU)), 1.0f);

  // two surfaces that show other values for it
  const fv::scene::MaterialEdits none;
  const std::vector<SurfaceView> both = {surface, {.material = &material, .edits = &none}};
  EXPECT_TRUE(fv::app::isMixed(both, edit::kRoughness));
  EXPECT_FALSE(fv::app::isMixed(both, edit::kOpacity));
  EXPECT_TRUE(fv::app::isEdited(both, edit::kRoughness));
}

TEST(MaterialValues, ALookSetsItsValuesAndTakesOffAnothersAndIsKnownAgain) {
  const auto& looks = fv::app::looks();
  const auto  glass = std::ranges::find(looks, std::string_view("glass"), &fv::app::Look::key);
  const auto  metal = std::ranges::find(looks, std::string_view("metal"), &fv::app::Look::key);
  ASSERT_NE(glass, looks.end());
  fv::scene::MaterialEdits edits;
  ASSERT_TRUE(edits.set(edit::kSheenColor, EditValue(glm::vec3(1))).empty());
  ASSERT_TRUE(edits.set(edit::kMetal, EditValue(std::string("gold"))).empty());
  for(const auto& [key, value] : fv::app::lookValues(*glass))
    ASSERT_TRUE(edits.set(key, value).empty()) << key;
  EXPECT_FALSE(edits.has(edit::kSheenColor));  // another look's
  EXPECT_FALSE(edits.has(edit::kMetal));       // a metal's, off for glass
  EXPECT_EQ(edits.text(edit::kAlphaMode), "blend");
  const fv::scene::Material material;
  const SurfaceView         surface{.material = &material, .edits = &edits};
  EXPECT_EQ(fv::app::lookOf(surface), "glass");
  ASSERT_TRUE(edits.set(edit::kRoughness, EditValue(0.5f)).empty());  // fine-tuned past it
  EXPECT_FALSE(fv::app::lookOf(surface));

  // a named metal goes with a metal's look, and comes off on another click
  for(const auto& [key, value] : fv::app::lookValues(*metal))
    ASSERT_TRUE(edits.set(key, value).empty()) << key;
  const fv::app::MetalChoice& gold = fv::app::metalChoices()[0];
  for(const auto& [key, value] : fv::app::metalValues(&gold))
    ASSERT_TRUE(edits.set(key, value).empty()) << key;
  EXPECT_EQ(fv::app::lookOf(surface), "metal");
  EXPECT_EQ(fv::app::metalOf(surface), "gold");
  for(const auto& [key, value] : fv::app::metalValues(nullptr))
    ASSERT_TRUE(edits.set(key, value).empty()) << key;
  EXPECT_FALSE(fv::app::metalOf(surface));
}

TEST(MaterialValues, ASurfacesSideIsTheFiguresOwn) {
  EXPECT_EQ(fv::app::surfaceLabel("Eye Left"), "Eye Left (figure's left)");
  EXPECT_EQ(fv::app::surfaceLabel("Face"), "Face");
  EXPECT_EQ(fv::app::surfaceLabel(""), "(unnamed)");
}

TEST(MaterialValues, AResetTakesOffTheSurfaceValuesNotTheBakes) {
  const auto reset = fv::app::valuesReset();
  const auto has   = [&](std::string_view key) {
    return std::ranges::contains(reset, key, [](const auto& v) { return std::string_view(v.first); });
  };
  EXPECT_TRUE(has(edit::kRoughness));
  EXPECT_TRUE(has(edit::kEmissiveIntensity));
  EXPECT_TRUE(has(edit::kMetal));
  for(const std::string_view bake : {edit::kTone, edit::kIrisColor, edit::kScleraColor, edit::kMakeupColor,
                                     edit::kRecolor, edit::kScatterScale, edit::kBaseMap, edit::kUvScaleU, edit::kFabric})
    EXPECT_FALSE(has(bake)) << bake;
  for(const auto& [key, value] : reset)
    EXPECT_FALSE(value) << key;
}

TEST(MaterialValues, ALibraryPresetsPartIsWhatItsNameSays) {
  using fv::app::PresetPart;
  EXPECT_EQ(fv::app::presetPartOf("Shader Presets/Iray/Gold.duf", "preset_shader"), PresetPart::Shader);
  EXPECT_EQ(fv::app::presetPartOf("People/Genesis 9/Materials/Gold.duf", "Preset/Shader"), PresetPart::Shader);
  EXPECT_EQ(fv::app::presetPartOf("People/Genesis 9/Characters/Leyla/Tattoos/Dragon.duf", "Preset/Layered-Image"), PresetPart::Tattoo);
  EXPECT_EQ(fv::app::presetPartOf("People/Genesis 9/Characters/Leyla/Makeup/Smoky Eyeshadow.duf", "Preset/Materials"),
            PresetPart::Makeup);
  EXPECT_EQ(fv::app::presetPartOf("People/Genesis 9/Characters/Leyla/Leyla MU 02.duf", "preset_material"), PresetPart::Makeup);
  EXPECT_EQ(fv::app::presetPartOf("People/Genesis 9/Materials/Prism/Eyes/Blue.duf", "preset_material"), PresetPart::Eyes);
  EXPECT_EQ(fv::app::presetPartOf("People/Genesis 9/Characters/Leyla/Eyebrows/Dark.duf", "preset_material"), PresetPart::Any);
  // "mu" inside a word isn't makeup; a skin by its name goes where it lands
  EXPECT_EQ(fv::app::presetPartOf("Props/Museum/Materials/Marble.duf", "preset_material"), PresetPart::Any);
  EXPECT_EQ(fv::app::presetPartOf("People/Genesis 9/Characters/Leyla/Skin Tan.duf", "preset_material"), PresetPart::Any);
}
