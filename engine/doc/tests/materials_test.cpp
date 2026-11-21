#include "engine/doc/document.hpp"

#include <gtest/gtest.h>

using fv::doc::madeMaterials;
using fv::doc::Prop;
using fv::scene::EditValue;
using fv::scene::MaterialEdits;
namespace edit = fv::scene::edit;

namespace {
std::shared_ptr<const fv::scene::Model> twoMaterials() {
  auto model       = std::make_shared<fv::scene::Model>();
  model->materials = {{.name = "Body", .roughness = 0.5f}, {.name = "Lips", .roughness = 0.5f}};
  model->images    = {std::make_shared<const fv::scene::Image>()};
  return model;
}
}  // namespace

TEST(DocMaterials, EditsAreDrawnOverTheModelsOwnWhichStaysAsItWas) {
  const auto                 model = twoMaterials();
  std::vector<MaterialEdits> edits(2);
  ASSERT_TRUE(edits[1].set(edit::kRoughness, EditValue(0.1f)).empty());
  Prop prop{.id = 1, .model = model};
  prop.materials = madeMaterials(*model, {}, nullptr, edits);
  ASSERT_TRUE(prop.materials);
  const auto drawn = fv::doc::materialsOf(prop);
  ASSERT_EQ(drawn.size(), 2u);
  EXPECT_FLOAT_EQ(drawn[0].roughness, 0.5f);
  EXPECT_FLOAT_EQ(drawn[1].roughness, 0.1f);
  EXPECT_FLOAT_EQ(model->materials[1].roughness, 0.5f);
  // the images are the model's own, shared
  EXPECT_EQ(fv::doc::imagesOf(prop)[0], model->images[0]);
  EXPECT_EQ(fv::doc::editsOf(prop, 1).number(edit::kRoughness), 0.1f);
  EXPECT_TRUE(fv::doc::editsOf(prop, 0).empty());
  EXPECT_TRUE(fv::doc::editsOf(prop, 7).empty());
}

TEST(DocMaterials, NothingMadeEditedOrChosenIsNone) {
  const auto model = twoMaterials();
  EXPECT_FALSE(madeMaterials(*model, {}, nullptr, std::vector<MaterialEdits>(2)));
  // presets chosen are kept, though the model was read with them
  fv::scene::MaterialChoices choices;
  choices.eyes      = "data/Hazel.duf";
  const auto chosen = madeMaterials(*model, choices, nullptr, {});
  ASSERT_TRUE(chosen);
  EXPECT_FALSE(chosen->drawn);  // drawn with its model's own
  EXPECT_EQ(chosen->choices.eyes, "data/Hazel.duf");
}

TEST(DocMaterials, MaterialsMadeAgainAreDrawnInPlaceOfTheModels) {
  const auto model = twoMaterials();
  auto       made  = std::make_shared<fv::scene::MaterialSet>();
  made->materials  = {{.name = "Body", .roughness = 0.9f}, {.name = "Lips", .roughness = 0.9f}};
  std::vector<MaterialEdits> edits(2);
  ASSERT_TRUE(edits[0].set(edit::kRoughness, EditValue(0.2f)).empty());
  Prop prop{.id = 1, .model = model};
  prop.materials   = madeMaterials(*model, {}, made, edits);
  const auto drawn = fv::doc::materialsOf(prop);
  EXPECT_FLOAT_EQ(drawn[0].roughness, 0.2f);
  EXPECT_FLOAT_EQ(drawn[1].roughness, 0.9f);
  EXPECT_FLOAT_EQ(made->materials[0].roughness, 0.9f);
}
