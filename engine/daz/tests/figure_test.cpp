#include "engine/daz/figure.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>

using fv::daz::AssetRequest;
using fv::daz::AssetStore;
using fv::daz::Library;
using fv::daz::loadAsset;

namespace {
std::filesystem::path library() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_daz_figure";
  std::filesystem::create_directories(path / "data");
  return path;
}
void write(const std::string& file, const std::string& text) {
  std::ofstream(library() / file, std::ios::binary) << text;
}

// A figure's asset: a geometry of two quads in two material groups, and a UV set; and a scene that
// puts it on and gives one group a material
void writeFigure() {
  write("data/figure.dsf", R"({"geometry_library": [{"id": "body", "type": "polygon_mesh",
      "vertices": {"count": 6, "values": [[0, 0, 0], [100, 0, 0], [200, 0, 0], [0, 0, 100], [100, 0, 100], [200, 0, 100]]},
      "polygon_material_groups": {"count": 2, "values": ["Skin", "Nails"]},
      "polylist": {"count": 2, "values": [[0, 0, 0, 3, 4, 1], [0, 1, 1, 4, 5, 2]]},
      "default_uv_set": "/data/figure.dsf#uvs"}],
    "uv_set_library": [{"id": "uvs", "uvs": {"count": 6, "values": [[0, 0], [0.5, 0], [1, 0], [0, 1], [0.5, 1], [1, 1]]},
      "polygon_vertex_indices": []}],
    "node_library": [{"id": "Figure", "type": "figure"}]})");
  write("data/figure.duf", R"({"scene": {
    "nodes": [{"id": "Figure", "url": "/data/figure.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/figure.dsf#body"}]}],
    "materials": [{"id": "Skin", "geometry": "#Figure-1", "groups": ["Skin"],
      "diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color", "value": [1, 0, 0]}}}]}})");
}
}  // namespace

TEST(DazFigure, ASceneNodesGeometryIsItsModelInMetresAPartAGroup) {
  writeFigure();
  AssetStore store(Library({library()}));
  const auto loaded = loadAsset(store, {.asset = "data/figure.duf", .worn = {{.asset = "data/missing.duf"}}});
  ASSERT_TRUE(loaded) << loaded.error();
  const fv::scene::Model& model = loaded->model;
  EXPECT_EQ(model.name, "figure");
  ASSERT_EQ(model.parts.size(), 2u);
  ASSERT_EQ(model.vertices.size(), 1u);
  EXPECT_EQ(model.vertices[0].vertices.texCoords.size(), model.vertices[0].vertices.positions.size());
  float widest = 0.0f;
  for(const glm::vec3& p : model.vertices[0].vertices.positions)
    widest = std::max(widest, p.x);
  EXPECT_FLOAT_EQ(widest, 2.0f);
  // the scene's material for Skin; Nails, which it gives none, a plain one
  EXPECT_EQ(model.materials[model.parts[0].material].baseColor, glm::vec4(1, 0, 0, 1));
  EXPECT_EQ(model.materials[model.parts[1].material].name, "Nails");
  // the worn item that isn't there is a note, not a failure
  ASSERT_EQ(loaded->notes.size(), 1u);
  EXPECT_NE(loaded->notes[0].find("missing.duf"), std::string::npos) << loaded->notes[0];
}

// A character whose post-load script puts a material preset on the eyes it loads, as Genesis 9's
// characters do (its path written from the library's root), wearing those eyes in a colour of their
// own, with a preset over the figure
TEST(DazFigure, PresetsGoOnAsTheCharactersScriptAndTheSceneFilePutThem) {
  writeFigure();
  write("data/character.duf", R"({"scene": {
    "nodes": [{"id": "Figure", "url": "/data/figure.dsf#Figure", "geometries": [{"id": "Figure-1", "url": "/data/figure.dsf#body"}]}],
    "materials": [{"id": "Skin", "geometry": "#Figure-1", "groups": ["Skin"],
      "diffuse": {"channel": {"id": "diffuse", "name": "Diffuse Color", "value": [1, 0, 0]}}}],
    "extra": [{"type": "scene_post_load_script", "settings": {"PostLoadAddons": {"type": "settings", "value": {
      "Follower/Attachment/Head/Face/Eyes": {"type": "settings", "value": {"AssetName": "Eyes", "AssetFile": "data/Eyes.duf",
        "Presets": {"type": "settings", "value": {"Mat": {"type": "settings", "value": {"PresetFile": "/data/eyes MAT.duf"}}}}}}}}}}]}})");
  write("data/eyes.duf", R"({"scene": {
    "nodes": [{"id": "Eyes-7", "name": "Eyes", "url": "/data/figure.dsf#Figure", "geometries": [{"id": "Eyes-1", "url": "/data/figure.dsf#body"}]}]}})");
  write("data/eyes MAT.duf", R"({"scene": {"animations": [
    {"url": "Eyes#materials/Skin:?diffuse/value", "keys": [[0, [0, 0, 1]]]},
    {"url": "Eyes#materials/Nails:?diffuse/value", "keys": [[0, [0, 0, 1]]]}]}})");
  write("data/hazel.duf", R"({"scene": {"animations": [{"url": "Eyes#materials/Nails:?diffuse/value", "keys": [[0, [0, 1, 0]]]}]}})");
  write("data/nails.duf", R"({"scene": {"animations": [{"url": "name://@selection#materials/Nails:?diffuse/value", "keys": [[0, [1, 1, 0]]]}]}})");
  AssetStore         store(Library({library()}));
  const AssetRequest request{.asset   = "data/character.duf",
                             .worn    = {{.asset = "data/eyes.duf", .color = "data/hazel.duf"}},
                             .presets = {"data/nails.duf"}};
  const auto         loaded = loadAsset(store, request);
  ASSERT_TRUE(loaded) << loaded.error();
  EXPECT_TRUE(loaded->notes.empty()) << loaded->notes[0];
  const fv::scene::Model& model = loaded->model;
  ASSERT_EQ(model.parts.size(), 4u);  // the figure's skin and nails, then the eyes'
  const auto colorOf = [&](size_t part) { return glm::vec3(model.materials[model.parts[part].material].baseColor); };
  EXPECT_EQ(colorOf(0), glm::vec3(1, 0, 0));  // the character's own
  EXPECT_EQ(colorOf(1), glm::vec3(1, 1, 0));  // the preset on the figure, which is selected
  EXPECT_EQ(colorOf(2), glm::vec3(0, 0, 1));  // the script's preset for the eyes
  EXPECT_EQ(colorOf(3), glm::vec3(0, 1, 0));  // the eyes' colour, over the script's
}

// With FV_DAZ_LIBRARY naming a content folder: a Genesis 9 character and what she wears, as a scene
// file has them, and how long they take
TEST(DazFigure, ACharacterAndHerWornItemsLoadFromARealLibrary) {
  char*  variable = nullptr;
  size_t length   = 0;
  if(_dupenv_s(&variable, &length, "FV_DAZ_LIBRARY") != 0 || !variable)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  const std::u8string root(reinterpret_cast<const char8_t*>(variable));
  std::free(variable);
  AssetStore         store(Library({std::filesystem::path(root)}));
  const AssetRequest request{
      .asset = "People/Genesis 9/Characters/Leyla 9.duf",
      .worn  = {{.asset = "data/Daz 3D/Genesis 9/Genesis 9 Eyelashes/Tools/Script Loads/Genesis 9 Eyelashes.duf"},
                {.asset = "data/Daz 3D/Genesis 9/Genesis 9 Eyes/Tools/Script Loads/Genesis 9 Eyes.duf"},
                {.asset = "data/Daz 3D/Genesis 9/Genesis 9 Mouth/Tools/Script Loads/Genesis 9 Mouth.duf"}}};
  const auto   started = std::chrono::steady_clock::now();
  const auto   loaded  = loadAsset(store, request);
  const double ms      = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  ASSERT_TRUE(loaded) << loaded.error();
  size_t triangles = 0;
  for(const auto& part : loaded->model.parts)
    triangles += part.triangleCount();
  std::printf("Leyla 9 and %zu worn items: %zu parts, %zu triangles, %zu materials, %zu images in %.0f ms\n",
              request.worn.size(), loaded->model.parts.size(), triangles, loaded->model.materials.size(),
              loaded->model.images.size(), ms);
  for(const std::string& note : loaded->notes)
    std::printf("  note: %s\n", note.c_str());
  EXPECT_GT(triangles, 40000u);
  // the eyes as the character's script dresses them: the moisture over them clear, the eyes' map read
  size_t eyes = 0;
  for(const fv::scene::Material& material : loaded->model.materials) {
    if(material.name.starts_with("EyeMoisture"))
      EXPECT_TRUE(material.film) << material.name;
    if(material.name == "Eye Left" || material.name == "Eye Right") {
      ++eyes;
      EXPECT_TRUE(material.baseColorTexture.image) << material.name;
    }
  }
  EXPECT_EQ(eyes, 2u);
}
