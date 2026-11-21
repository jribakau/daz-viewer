#include "engine/daz/material.hpp"

#include <gtest/gtest.h>

using fv::daz::Channels;
using fv::daz::DsonFile;
using fv::daz::Element;
using fv::daz::lower;
using fv::scene::Material;

namespace {
std::shared_ptr<const DsonFile> parsed(const std::string& text) {
  auto file = DsonFile::parse({reinterpret_cast<const std::byte*>(text.data()), text.size()}, "data/skin.duf");
  EXPECT_TRUE(file) << file.error();
  return *file;
}

// A shader's definition (PBRSkin's, cut down) and a scene's material over it, as a character file has
const std::string kSkin = R"({
  "image_library": [{"id": "nails-1", "map": [{"url": "/Runtime/Textures/Nails%201.jpg"}]}],
  "material_library": [{"id": "PBRSkin", "extra": [{"type": "studio/material/daz_brick"}, {"type": "studio_material_channels", "channels": [
    {"channel": {"id": "Dual Lobe Specular Weight", "value": 0.5}},
    {"channel": {"id": "Specular Lobe 1 Roughness", "value": 0.6}},
    {"channel": {"id": "Cutout Opacity", "value": 1}},
    {"channel": {"id": "Normal Map", "value": 1, "image_file": "/Runtime/Textures/Default_NM.jpg"}}]}]}],
  "scene": {"materials": [{"id": "Nails", "diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color",
      "value": [0.75, 0.75, 0.75], "current_value": [1, 0.5, 0.25], "image": "#nails-1"}},
    "extra": [{"type": "studio_material_channels", "channels": [
      {"channel": {"id": "Specular Lobe 1 Roughness", "current_value": 0.3}},
      {"channel": {"id": "Normal Map", "value": 0.8, "image": null}}]}]}]}
})";
}  // namespace

TEST(DazMaterial, TheScenesChannelsLieOverTheDefinitionsTheCurrentValueWinning) {
  const auto file = parsed(kSkin);
  Channels   channels;
  channels.take(*file->entry("PBRSkin", "material_library"), *file);
  Element scene = file->root().at_key("scene").at_key("materials").at(0).value_unsafe();
  channels.take(scene, *file);
  EXPECT_EQ(channels.color("Diffuse Color"), glm::vec3(1, 0.5f, 0.25f));
  EXPECT_EQ(channels.image("Diffuse Color"), "Runtime/Textures/Nails 1.jpg");   // the image library's, decoded
  EXPECT_FLOAT_EQ(float(*channels.number("Specular Lobe 1 Roughness")), 0.3f);  // kept as a float, as the GPU reads it
  EXPECT_FALSE(channels.image("Normal Map"));                                   // cleared by the scene
  EXPECT_EQ(channels.shader(), "studio/material/daz_brick");

  const auto lowered = lower(channels, "Nails");
  EXPECT_EQ(lowered.material.baseColor, glm::vec4(1, 0.5f, 0.25f, 1));
  EXPECT_FLOAT_EQ(lowered.material.roughness, 0.3f);  // the dual lobe's first
  EXPECT_FLOAT_EQ(lowered.material.metallic, 0.0f);
  EXPECT_EQ(lowered.material.alpha, Material::Alpha::Opaque);
  EXPECT_EQ(lowered.images.baseColor, "Runtime/Textures/Nails 1.jpg");
  EXPECT_FALSE(lowered.images.normal);
}

TEST(DazMaterial, ACutOutIsSeenThroughAndARefractingSurfaceIsClear) {
  const auto file = parsed(R"({"scene": {"materials": [
    {"id": "Lashes", "extra": [{"type": "studio_material_channels", "channels": [{"channel": {"id": "Cutout Opacity", "value": 1, "image_file": "/Runtime/Lashes_Cutout.png"}}]}]},
    {"id": "Cornea", "extra": [{"type": "studio_material_channels", "channels": [{"channel": {"id": "Refraction Weight", "value": 1}}]}]}]}})");
  Channels   lashes, cornea;
  lashes.take(file->root().at_key("scene").at_key("materials").at(0).value_unsafe(), *file);
  cornea.take(file->root().at_key("scene").at_key("materials").at(1).value_unsafe(), *file);
  const auto cut = lower(lashes, "Lashes");
  EXPECT_EQ(cut.material.alpha, Material::Alpha::Blend);
  EXPECT_EQ(cut.images.opacity, "Runtime/Lashes_Cutout.png");
  const auto clear = lower(cornea, "Cornea");
  EXPECT_EQ(clear.material.alpha, Material::Alpha::Blend);
  EXPECT_TRUE(clear.material.film);
  EXPECT_FLOAT_EQ(clear.material.baseColor.w, 0.0f);
}

TEST(DazMaterial, AnImageIsItsFileOrWhereALayeredImageIsToCompositeIt) {
  const auto file = parsed(R"({"image_library": [
    {"id": "Skin", "map": [{"url": "/Runtime/Textures/Skin%201.jpg"}]},
    {"id": "Eye Color-3", "map_size": [4096, 4096], "map": [{"color": [1, 1, 1]}, {"url": "/Runtime/Textures/Sclera.jpg"}]},
    {"id": "Off", "map": [{"url": "/Runtime/Textures/Off.jpg", "active": false}]}]})");
  EXPECT_EQ(fv::daz::libraryImage("#Skin", *file), "Runtime/Textures/Skin 1.jpg");
  EXPECT_EQ(fv::daz::libraryImage("#Eye%20Color-3", *file), "layered:data/skin.duf#Eye Color-3");
  EXPECT_FALSE(fv::daz::libraryImage("#Off", *file));
  EXPECT_FALSE(fv::daz::libraryImage("#Missing", *file));
}
