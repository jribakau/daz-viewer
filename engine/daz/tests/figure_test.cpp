#include "engine/daz/figure.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>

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
  AssetStore                     store(Library({library()}));
  const std::vector<std::string> worn   = {"data/missing.duf"};
  const auto                     loaded = loadAsset(store, "data/figure.duf", worn);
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

// With FV_DAZ_LIBRARY naming a content folder: a Genesis 9 character and what she wears, as a scene
// file has them, and how long they take
TEST(DazFigure, ACharacterAndHerWornItemsLoadFromARealLibrary) {
  char*  variable = nullptr;
  size_t length   = 0;
  if(_dupenv_s(&variable, &length, "FV_DAZ_LIBRARY") != 0 || !variable)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  const std::u8string root(reinterpret_cast<const char8_t*>(variable));
  std::free(variable);
  AssetStore                     store(Library({std::filesystem::path(root)}));
  const std::vector<std::string> worn = {
      "data/Daz 3D/Genesis 9/Genesis 9 Eyelashes/Tools/Script Loads/Genesis 9 Eyelashes.duf",
      "data/Daz 3D/Genesis 9/Genesis 9 Eyes/Tools/Script Loads/Genesis 9 Eyes.duf",
      "data/Daz 3D/Genesis 9/Genesis 9 Mouth/Tools/Script Loads/Genesis 9 Mouth.duf",
  };
  const auto   started = std::chrono::steady_clock::now();
  const auto   loaded  = loadAsset(store, "People/Genesis 9/Characters/Leyla 9.duf", worn);
  const double ms      = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  ASSERT_TRUE(loaded) << loaded.error();
  size_t triangles = 0;
  for(const auto& part : loaded->model.parts)
    triangles += part.triangleCount();
  std::printf("Leyla 9 and %zu worn items: %zu parts, %zu triangles, %zu materials, %zu images in %.0f ms\n", worn.size(),
              loaded->model.parts.size(), triangles, loaded->model.materials.size(), loaded->model.images.size(), ms);
  for(const std::string& note : loaded->notes)
    std::printf("  note: %s\n", note.c_str());
  EXPECT_GT(triangles, 40000u);
}
