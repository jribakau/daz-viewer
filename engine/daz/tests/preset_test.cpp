#include "engine/daz/preset.hpp"

#include <gtest/gtest.h>

#include <format>
#include <fstream>

using fv::daz::applyPreset;
using fv::daz::AssetStore;
using fv::daz::Channels;
using fv::daz::DsonFile;
using fv::daz::kWholeMaterial;
using fv::daz::Library;
using fv::daz::Surface;

namespace {
std::filesystem::path library() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_daz_preset";
  std::filesystem::create_directories(path / "data");
  return path;
}

std::shared_ptr<const DsonFile> parsed(const std::string& text, const std::string& name = "data/preset.duf") {
  auto file = DsonFile::parse({reinterpret_cast<const std::byte*>(text.data()), text.size()}, name);
  EXPECT_TRUE(file) << file.error();
  return *file;
}

// A surface as a scene's material leaves it: an Iray Uber one, its diffuse red and its map
Surface surface(uint32_t item, std::string node, std::string group) {
  static const auto material = parsed(R"({"material": {"diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color",
      "value": [1, 0, 0], "image_file": "/Runtime/Textures/Own.jpg"}}, "extra": [{"type": "studio/material/uber_iray"},
      {"type": "studio_material_channels", "channels": [{"channel": {"id": "Glossy Layered Weight", "value": 1}}]}]}})",
                                      "data/scene.duf");
  Surface out{.item = item, .node = std::move(node), .group = std::move(group), .shader = "studio/material/uber_iray"};
  out.channels.take(material->root().at_key("material").value_unsafe(), *material);
  return out;
}

// A preset's animation: `url`'s property set to `value` (JSON) at time 0
std::string animation(const std::string& url, const std::string& value) {
  return std::format(R"({{"url": "{}", "keys": [[0, {}]]}})", url, value);
}
}  // namespace

TEST(DazPreset, AHierarchicalPresetSetsTheSurfacesOfTheNodeItNames) {
  AssetStore           store(Library({library()}));
  std::vector<Surface> surfaces = {surface(0, "Figure", "Iris"), surface(1, "Eyes", "Iris")};
  const auto preset = parsed(std::format(R"({{
    "image_library": [{{"id": "iris-nm", "map": [{{"url": "/Runtime/Textures/Iris%20NM.jpg"}}]}}],
    "scene": {{"nodes": [{{"id": "Eyes-1", "url": "name://@selection/Figure:/Eyes:"}}],
      "animations": [{}, {}, {}]}}}})",
                                         animation("Eyes-1#materials/Iris:?diffuse/value", "[0, 1, 0]"),
                                         animation("Eyes-1#materials/Iris:?extra/studio_material_channels/channels/"
                                                   "Normal%20Map/image",
                                                   R"("#iris-nm")"),
                                         animation("Eyes-1#materials/Iris:?diffuse/image_modification/scale", "2")));
  const auto result = applyPreset(store, *preset, surfaces, 0);
  EXPECT_EQ(result.changed, 1u);
  // the eyes' iris, not the figure's of the same name, though the figure is selected
  EXPECT_EQ(surfaces[1].channels.color("Diffuse Color"), glm::vec3(0, 1, 0));
  EXPECT_EQ(surfaces[1].channels.image("Normal Map"), "Runtime/Textures/Iris NM.jpg");
  EXPECT_EQ(surfaces[0].channels.color("Diffuse Color"), glm::vec3(1, 0, 0));
}

TEST(DazPreset, ASelectionPresetSetsTheSelectedItemsSurfacesOfItsNames) {
  AssetStore           store(Library({library()}));
  std::vector<Surface> surfaces = {surface(0, "Figure", "Skin"), surface(1, "Shirt", "Skin")};
  const auto           preset   = parsed(std::format(
      R"({{"scene": {{"animations": [{}, {}, {}]}}}})",
      animation("name://@selection#materials/Skin:?extra/studio_material_channels/channels/Cutout%20Opacity/value", "0.5"),
      animation("name://@selection#materials/Skin:?diffuse/image", "null"),
      animation("name://@selection#materials/Lips:?diffuse/value", "[0, 0, 1]")));
  const auto           result   = applyPreset(store, *preset, surfaces, 1);
  EXPECT_EQ(surfaces[1].channels.number("Cutout Opacity"), 0.5);
  EXPECT_FALSE(surfaces[1].channels.image("Diffuse Color"));  // a map the preset takes off
  EXPECT_FALSE(surfaces[0].channels.number("Cutout Opacity"));
  EXPECT_EQ(result.missing, std::vector<std::string>{"Lips"});
}

TEST(DazPreset, AShaderPresetThatNamesNoSurfaceSetsTheSelectionsOfItsShader) {
  AssetStore           store(Library({library()}));
  std::vector<Surface> surfaces = {surface(1, "Hair", "Front"), surface(1, "Hair", "Back"), surface(1, "Scalp", "Cap"),
                                   surface(0, "Figure", "Skin")};
  for(size_t i : {0, 1, 3})
    surfaces[i].shader = "OmniHair Root-Tip Blend";
  // a hair colour, as a product's MATs folder has one: a shader of its own and the selection's surfaces
  const auto preset = parsed(std::format(
      R"({{"asset_info": {{"type": "preset_shader"}}, "scene": {{
        "materials": [{{"url": "/data/Daz%203D/Built-in%20Content/OmniSurface/OmniHair%20Root-Tip%20Blend.dsf#OmniHair%20Root-Tip%20Blend",
          "extra": [{{"type": "studio/material/daz_brick"}}]}}],
        "animations": [{}]}}}})",
      animation("name://@selection#materials:?extra/studio_material_channels/channels/Melanin/value", "0.9")));
  EXPECT_EQ(applyPreset(store, *preset, surfaces, 1).changed, 2u);
  EXPECT_NEAR(surfaces[0].channels.number("Melanin").value_or(0.0), 0.9, 1e-6);
  EXPECT_NEAR(surfaces[1].channels.number("Melanin").value_or(0.0), 0.9, 1e-6);
  EXPECT_FALSE(surfaces[2].channels.number("Melanin"));  // its scalp, of another shader
  EXPECT_FALSE(surfaces[3].channels.number("Melanin"));  // another item's
}

TEST(DazPreset, APresetForAnotherItemSetsItsValuesThereButKeepsTheMaps) {
  AssetStore           store(Library({library()}));
  std::vector<Surface> surfaces = {surface(1, "CardBrows", "Brows")};
  // made for fiber brows, which aren't worn: its values go on the selected brows of that surface
  const auto preset = parsed(std::format(R"({{"scene": {{"animations": [{}, {}]}}}})",
                                         animation("FiberBrows#materials/Brows:?diffuse/value", "[0, 0, 1]"),
                                         animation("FiberBrows#materials/Brows:?diffuse/image", "null")));
  EXPECT_EQ(applyPreset(store, *preset, surfaces, 1).changed, 1u);
  EXPECT_EQ(surfaces[0].channels.color("Diffuse Color"), glm::vec3(0, 0, 1));
  EXPECT_EQ(surfaces[0].channels.image("Diffuse Color"), "Runtime/Textures/Own.jpg");
}

TEST(DazPreset, AWholeMaterialOfAnotherShaderStartsTheSurfaceFromItsDefinition) {
  std::ofstream(library() / "data/pbrskin.dsf", std::ios::binary) << R"({"material_library": [{"id": "PBRSkin",
      "extra": [{"type": "studio/material/daz_brick"}, {"type": "studio_material_channels", "channels": [
        {"channel": {"id": "Dual Lobe Specular Weight", "value": 0.5}}]}]}]})";
  AssetStore           store(Library({library()}));
  std::vector<Surface> surfaces = {surface(0, "Figure", "Skin")};
  std::string          animations;
  for(size_t i = 0; i < kWholeMaterial; ++i)
    animations +=
        animation(std::format("name://@selection#materials/Skin:?extra/studio_material_channels/channels/Value%20{}/value", i), "1")
        + ",";
  animations += animation("name://@selection#materials/Skin:?diffuse/value", "[0, 1, 0]");
  const auto preset = parsed(std::format(R"({{"scene": {{
    "materials": [{{"url": "/data/pbrskin.dsf#PBRSkin", "groups": ["Skin"], "extra": [{{"type": "studio/material/daz_brick"}}]}}],
    "animations": [{}]}}}})",
                                         animations));
  applyPreset(store, *preset, surfaces, 0);
  const Channels& skin = surfaces[0].channels;
  EXPECT_EQ(surfaces[0].shader, "PBRSkin");
  EXPECT_EQ(skin.number("Dual Lobe Specular Weight"), 0.5);  // its definition's
  EXPECT_FALSE(skin.number("Glossy Layered Weight"));        // Iray Uber's, gone
  EXPECT_FALSE(skin.image("Diffuse Color"));                 // the old map with it
  EXPECT_EQ(skin.color("Diffuse Color"), glm::vec3(0, 1, 0));
}

TEST(DazPreset, AFewValuesOfAnotherShaderGoOverTheSurfaceAsItIs) {
  AssetStore           store(Library({library()}));
  std::vector<Surface> surfaces = {surface(0, "Figure", "Lips")};
  const auto preset = parsed(std::format(R"({{"scene": {{
    "materials": [{{"url": "/data/pbrskin.dsf#PBRSkin", "groups": ["Lips"], "extra": [{{"type": "studio/material/daz_brick"}}]}}],
    "animations": [{}]}}}})",
                                         animation("name://@selection#materials/Lips:?diffuse/value", "[0, 1, 0]")));
  applyPreset(store, *preset, surfaces, 0);
  EXPECT_EQ(surfaces[0].shader, "studio/material/uber_iray");
  EXPECT_EQ(surfaces[0].channels.number("Glossy Layered Weight"), 1.0);
  EXPECT_EQ(surfaces[0].channels.color("Diffuse Color"), glm::vec3(0, 1, 0));
}

TEST(DazPreset, ANameStandsForTheSurfacesItWasSplitIntoThenForAPrefixedOne) {
  AssetStore           store(Library({library()}));
  std::vector<Surface> surfaces = {surface(1, "Lashes", "Eyelashes Upper"), surface(1, "Lashes", "Eyelashes Lower"),
                                   surface(1, "Lashes", "Eyelashes Tips Extra"), surface(1, "Shirt", "FE Base")};
  const auto preset = parsed(std::format(R"({{"scene": {{"animations": [{}, {}]}}}})",
                                         animation("Lashes#materials/Eyelashes:?diffuse/value", "[0, 0, 1]"),
                                         animation("name://@selection#materials/Base:?diffuse/value", "[0, 1, 0]")));
  EXPECT_EQ(applyPreset(store, *preset, surfaces, 1).changed, 4u);
  for(size_t i = 0; i < 3; ++i)
    EXPECT_EQ(surfaces[i].channels.color("Diffuse Color"), glm::vec3(0, 0, 1)) << surfaces[i].group;
  EXPECT_EQ(surfaces[3].channels.color("Diffuse Color"), glm::vec3(0, 1, 0));
}
