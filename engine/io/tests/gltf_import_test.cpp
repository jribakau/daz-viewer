#include "engine/io/gltf_import.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>
#include <stb_image_write.h>  // its code is image_decode_test.cpp's

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <fstream>
#include <limits>
#include <string_view>
#include <vector>

using fv::io::importGltf;

namespace {

// A folder of the test's own, emptied first
std::filesystem::path testFolder(const std::string& name) {
  const std::filesystem::path folder = std::filesystem::path(testing::TempDir()) / ("fv_gltf_import_" + name);
  std::filesystem::remove_all(folder);
  std::filesystem::create_directories(folder);
  return folder;
}

void write(const std::filesystem::path& path, const std::string& text) {
  std::ofstream(path, std::ios::binary) << text;
}

template <typename T>
void append(std::vector<char>& bytes, std::initializer_list<T> values) {
  for(const T v : values) {
    char raw[sizeof(T)];
    std::memcpy(raw, &v, sizeof(T));
    bytes.insert(bytes.end(), raw, raw + sizeof(T));
  }
}

std::string base64(const std::vector<char>& bytes) {
  constexpr std::string_view digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string                text;
  for(size_t i = 0; i < bytes.size(); i += 3) {
    // three bytes make four digits; a last group of n < 3 bytes makes n + 1 digits and '=' for the rest
    const size_t n     = std::min<size_t>(3, bytes.size() - i);
    uint32_t     group = 0;
    for(size_t j = 0; j < 3; ++j)
      group = group << 8 | (j < n ? uint8_t(bytes[i + j]) : 0u);
    for(size_t j = 0; j < 4; ++j)
      text += j <= n ? digits[(group >> (18 - 6 * j)) & 63] : '=';
  }
  return text;
}

void padTo4(std::string& bytes, char with) {
  bytes.append((4 - bytes.size() % 4) % 4, with);
}

// A GLB of the JSON and, when there is one, the binary chunk
void writeGlb(const std::filesystem::path& path, std::string json, std::string bin) {
  padTo4(json, ' ');
  padTo4(bin, '\0');
  std::vector<char> glb;
  const uint32_t    length = uint32_t(12 + 8 + json.size() + (bin.empty() ? 0 : 8 + bin.size()));
  append<uint32_t>(glb, {0x46546C67, 2, length});
  append<uint32_t>(glb, {uint32_t(json.size()), 0x4E4F534A});
  glb.insert(glb.end(), json.begin(), json.end());
  if(!bin.empty()) {
    append<uint32_t>(glb, {uint32_t(bin.size()), 0x004E4942});
    glb.insert(glb.end(), bin.begin(), bin.end());
  }
  std::ofstream(path, std::ios::binary).write(glb.data(), std::streamsize(glb.size()));
}

// Where a file's buffer is: every container a glTF can use, each read a different way
enum class Container {
  ExternalFile,    // .gltf and a .bin beside it, mapped
  Glb,             // the binary chunk, mapped where it lies
  DataUri,         // base64 in the JSON, decoded by fastgltf
  GlbWithoutChunk  // a GLB of JSON alone, its buffer a data URI
};

std::string containerName(const testing::TestParamInfo<Container>& info) {
  constexpr std::array<const char*, 4> names = {"ExternalFile", "Glb", "DataUri", "GlbWithoutChunk"};
  return names[size_t(info.param)];
}

// Two meshes over one buffer: a triangle with positions only (no normals, no indices), and a quad
// with normals and 16-bit indices that two nodes use, one the other's child.
std::filesystem::path writeTwoMeshes(const std::filesystem::path& folder, Container container) {
  std::vector<char> bin;
  append<float>(bin, {0, 0, 0, 1, 0, 0, 0, 1, 0});           // 0: the triangle's positions, 36 bytes
  append<float>(bin, {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0});  // 36: the quad's positions, 48
  append<float>(bin, {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1});  // 84: its normals, 48
  append<uint16_t>(bin, {0, 1, 2, 0, 2, 3});                 // 132: its indices, 12

  std::string buffer;
  switch(container) {
    case Container::ExternalFile:
      std::ofstream(folder / "two.bin", std::ios::binary).write(bin.data(), std::streamsize(bin.size()));
      buffer = R"({"uri": "two.bin", "byteLength": 144})";
      break;
    case Container::Glb:
      buffer = R"({"byteLength": 144})";
      break;
    case Container::DataUri:
    case Container::GlbWithoutChunk:
      buffer = R"({"uri": "data:application/octet-stream;base64,)" + base64(bin) + R"(", "byteLength": 144})";
      break;
  }

  const std::string json = R"({
  "asset": {"version": "2.0"},
  "buffers": [)" + buffer + R"(],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 36},
    {"buffer": 0, "byteOffset": 36, "byteLength": 48},
    {"buffer": 0, "byteOffset": 84, "byteLength": 48},
    {"buffer": 0, "byteOffset": 132, "byteLength": 12}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
    {"bufferView": 1, "componentType": 5126, "count": 4, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
    {"bufferView": 2, "componentType": 5126, "count": 4, "type": "VEC3"},
    {"bufferView": 3, "componentType": 5123, "count": 6, "type": "SCALAR"}],
  "materials": [{"name": "violet", "pbrMetallicRoughness": {"baseColorFactor": [0.5, 0.25, 1, 1], "metallicFactor": 0.2, "roughnessFactor": 0.7}}],
  "meshes": [
    {"primitives": [{"attributes": {"POSITION": 0}}]},
    {"primitives": [{"attributes": {"POSITION": 1, "NORMAL": 2}, "indices": 3, "material": 0}]}],
  "nodes": [
    {"mesh": 0, "translation": [1, 2, 3]},
    {"mesh": 1, "scale": [2, 2, 2], "children": [2]},
    {"mesh": 1, "translation": [0, 0, 5]}],
  "scenes": [{"nodes": [0, 1]}],
  "scene": 0
})";
  switch(container) {
    case Container::Glb:
      writeGlb(folder / "two.glb", json, std::string(bin.begin(), bin.end()));
      return folder / "two.glb";
    case Container::GlbWithoutChunk:
      writeGlb(folder / "two.glb", json, {});
      return folder / "two.glb";
    default:
      write(folder / "two.gltf", json);
      return folder / "two.gltf";
  }
}

bool near(const glm::mat4& a, const glm::mat4& b) {
  for(int c = 0; c < 4; ++c)
    for(int r = 0; r < 4; ++r)
      if(std::abs(a[c][r] - b[c][r]) > 1e-5f)
        return false;
  return true;
}

// A .gltf of a test's own making, its one buffer a data URI filled an accessor at a time
class GltfBuilder {
public:
  // Adds the values as an accessor of `type` ("VEC3", ...) and `componentType` (5126 float, ...),
  // in a view of its own; `more` goes into the accessor's JSON as it is. Returns its index.
  template <typename T>
  size_t add(const std::vector<T>& values, int componentType, std::string_view type, std::string_view more = {}) {
    const auto components = [&] {
      return type == "SCALAR" ? 1u : type == "VEC2" ? 2u : type == "VEC3" ? 3u : type == "VEC4" ? 4u : 16u;
    };
    m_bin.resize((m_bin.size() + 3) / 4 * 4);  // each view 4-aligned
    const size_t offset = m_bin.size();
    for(const T v : values)
      append<T>(m_bin, {v});
    m_views.push_back(std::format(R"({{"buffer": 0, "byteOffset": {}, "byteLength": {}}})", offset, m_bin.size() - offset));
    m_accessors.push_back(std::format(R"({{"bufferView": {}, "componentType": {}, "count": {}, "type": "{}"{}}})",
                                      m_views.size() - 1, componentType, values.size() / components(), type, more));
    return m_accessors.size() - 1;
  }

  // POSITION, which glTF wants the bounds of
  size_t positions(const std::vector<float>& xyz) {
    glm::vec3 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
    for(size_t i = 0; i + 2 < xyz.size(); i += 3) {
      lo = glm::min(lo, glm::vec3(xyz[i], xyz[i + 1], xyz[i + 2]));
      hi = glm::max(hi, glm::vec3(xyz[i], xyz[i + 1], xyz[i + 2]));
    }
    return add(xyz, 5126, "VEC3",
               std::format(R"(, "min": [{}, {}, {}], "max": [{}, {}, {}])", lo.x, lo.y, lo.z, hi.x, hi.y, hi.z));
  }

  // Writes the file, `rest` being the JSON's other members ("meshes": ..., "nodes": ...)
  std::filesystem::path save(const std::filesystem::path& path, std::string_view rest) const {
    auto join = [](const std::vector<std::string>& items) {
      std::string text;
      for(const std::string& item : items)
        text += (text.empty() ? "" : ",\n    ") + item;
      return text;
    };
    write(path, std::format(R"({{
  "asset": {{"version": "2.0"}},
  "buffers": [{{"uri": "data:application/octet-stream;base64,{}", "byteLength": {}}}],
  "bufferViews": [{}],
  "accessors": [{}],
  {}
}})",
                            base64(m_bin), m_bin.size(), join(m_views), join(m_accessors), rest));
    return path;
  }

private:
  std::vector<char>        m_bin;
  std::vector<std::string> m_views;
  std::vector<std::string> m_accessors;
};

// A triangle skinned to two joints, as tests vary it: "root", moved 1 along Z, and its child "arm",
// bound at x = 1 and turned 90 degrees about Z. The mesh's own node is moved 100 along X, which a
// skin ignores. By default vertex 0 is the root's, vertex 1 the arm's, vertex 2 three quarters the
// root's and a quarter the arm's.
struct SkinnedTriangle {
  std::vector<uint16_t> joints  = {0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0};
  std::vector<float>    weights = {1, 0, 0, 0, 1, 0, 0, 0, 0.75f, 0.25f, 0, 0};
  // a second set of influences, eight-bit joints and normalized eight-bit weights, if not empty
  std::vector<uint8_t> joints1, weights1;
  bool                 rootHidden = false;

  std::filesystem::path write(const std::filesystem::path& folder) const {
    GltfBuilder  gltf;
    const size_t positions = gltf.positions({0, 0, 0, 2, 0, 0, 0, 1, 0});
    const size_t normals   = gltf.add<float>({0, 0, 1, 1, 0, 0, 0, 0, 1}, 5126, "VEC3");
    const size_t j0        = gltf.add(joints, 5123, "VEC4");
    const size_t w0        = gltf.add(weights, 5126, "VEC4");
    std::string  secondSet;
    if(!joints1.empty())
      secondSet = std::format(R"(, "JOINTS_1": {}, "WEIGHTS_1": {})", gltf.add(joints1, 5121, "VEC4"),
                              gltf.add(weights1, 5121, "VEC4", R"(, "normalized": true)"));
    // the root's bind is where it is made (identity); the arm's, at x = 1
    const size_t inverseBinds = gltf.add<float>(
        {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -1, 0, 0, 1}, 5126, "MAT4");
    return gltf.save(folder / "skinned.gltf",
                     std::format(R"("extensionsUsed": ["KHR_node_visibility"],
  "meshes": [{{"primitives": [{{"attributes": {{"POSITION": {}, "NORMAL": {}, "JOINTS_0": {}, "WEIGHTS_0": {}{}}}}}]}}],
  "skins": [{{"joints": [1, 2], "inverseBindMatrices": {}}}],
  "nodes": [
    {{"mesh": 0, "skin": 0, "translation": [100, 0, 0]}},
    {{"name": "root", "translation": [0, 0, 1], "children": [2]{}}},
    {{"name": "arm", "translation": [1, 0, 0], "rotation": [0, 0, 0.70710678, 0.70710678]}}],
  "scenes": [{{"nodes": [0, 1]}}])",
                                 positions, normals, j0, w0, secondSet, inverseBinds,
                                 rootHidden ? R"(, "extensions": {"KHR_node_visibility": {"visible": false}})" : ""));
  }
};

// The model as the renderer takes it: posed as the file has it, placed as it stands
fv::scene::RenderScene drawn(const fv::io::ImportResult& result) {
  fv::scene::RenderScene scene;
  fv::scene::flatten(result.model, {}, glm::mat4(1.0f), scene);
  return scene;
}

void expectNear(const glm::vec3& actual, const glm::vec3& expected) {
  EXPECT_NEAR(glm::distance(actual, expected), 0.0f, 1e-5f)
      << "(" << actual.x << ", " << actual.y << ", " << actual.z << ") where (" << expected.x << ", " << expected.y
      << ", " << expected.z << ") was expected";
}

}  // namespace

class GltfImportFrom : public testing::TestWithParam<Container> {};

INSTANTIATE_TEST_SUITE_P(EveryContainer,
                         GltfImportFrom,
                         testing::Values(Container::ExternalFile, Container::Glb, Container::DataUri, Container::GlbWithoutChunk),
                         containerName);

TEST_P(GltfImportFrom, ReadsPartsOncePlacesThemByTheirNodesAndFillsInWhatTheFileLeftOut) {
  const auto path   = writeTwoMeshes(testFolder(containerName({GetParam(), 0})), GetParam());
  const auto result = importGltf(path);
  ASSERT_TRUE(result.ok()) << result.error;
  const fv::scene::RenderScene scene = drawn(result);
  EXPECT_EQ(result.model.name, path.filename().string());
  ASSERT_EQ(scene.parts.size(), 2u);       // the quad's mesh is read once
  ASSERT_EQ(scene.placements.size(), 3u);  // and placed twice
  EXPECT_TRUE(scene.firstProblem().empty()) << scene.firstProblem();

  // the triangle: indices made up, and no normals, so its face is shaded flat (glTF's rule)
  const auto& triangle = scene.parts[scene.placements[0].part];
  EXPECT_EQ(triangle.indices, (std::vector<uint32_t>{0, 1, 2}));
  EXPECT_EQ(scene.vertices[triangle.vertices].positions.size(), 3u);
  EXPECT_TRUE(scene.vertices[triangle.vertices].normals.empty());
  EXPECT_TRUE(near(scene.placements[0].toWorld, glm::translate(glm::mat4(1.0f), glm::vec3(1, 2, 3))));

  // the quad, under a parent that scales by 2: the child's world is the parent's times its own
  EXPECT_EQ(scene.placements[1].part, scene.placements[2].part);
  const auto& quad = scene.parts[scene.placements[1].part];
  EXPECT_EQ(quad.indices, (std::vector<uint32_t>{0, 1, 2, 0, 2, 3}));
  EXPECT_EQ(scene.vertices[quad.vertices].normals.size(), 4u);
  const glm::mat4 parent = glm::scale(glm::mat4(1.0f), glm::vec3(2.0f));
  EXPECT_TRUE(near(scene.placements[1].toWorld, parent));
  EXPECT_TRUE(near(scene.placements[2].toWorld, parent * glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, 5))));

  // materials: the file's, and a default for the triangle, which names none
  ASSERT_EQ(scene.materials.size(), 2u);
  EXPECT_EQ(scene.materials[quad.material].name, "violet");
  EXPECT_FLOAT_EQ(scene.materials[quad.material].baseColor.y, 0.25f);
  EXPECT_FLOAT_EQ(scene.materials[quad.material].roughness, 0.7f);
  EXPECT_EQ(scene.materials[triangle.material].name, "default");

  EXPECT_EQ(scene.placedTriangleCount(), 1u + 2u + 2u);
  const auto bounds = scene.bounds();
  EXPECT_NEAR(bounds.max.z, 10.0f, 1e-5f);  // the child quad at z = 2 * 5
  EXPECT_NEAR(bounds.max.x, 2.0f, 1e-5f);   // the triangle's 1 + 1, the quads' 2 * 1
}

TEST(GltfImport, AFileNameOutsideTheSystemCodePageComesThroughAsUtf8) {
  // CJK is in no Western code page: unless the process's code page is UTF-8 (cmake/utf8.manifest),
  // the name's narrow string throws or comes out as '?'
  const auto                  folder = testFolder("utf8");
  const std::filesystem::path path   = folder / std::filesystem::path(u8"模型.gltf");
  std::filesystem::rename(writeTwoMeshes(folder, Container::DataUri), path);
  const auto result = importGltf(path);
  ASSERT_TRUE(result.ok()) << result.error;
  EXPECT_EQ(result.model.name, std::string(reinterpret_cast<const char*>(u8"模型.gltf")));
}

TEST(GltfImport, AMissingFileIsAnErrorThatNamesIt) {
  const auto result = importGltf(testFolder("missing") / "nothing.glb");
  EXPECT_FALSE(result.ok());
  EXPECT_NE(result.error.find("nothing.glb"), std::string::npos) << result.error;
}

TEST(GltfImport, ABufferShorterThanItSaysIsRefused) {
  const auto folder = testFolder("short");
  const auto path   = writeTwoMeshes(folder, Container::ExternalFile);
  std::filesystem::resize_file(folder / "two.bin", 100);  // the quad's normals and indices cut off
  const auto result = importGltf(path);
  EXPECT_FALSE(result.ok());
  EXPECT_NE(result.error.find("buffer 0"), std::string::npos) << result.error;
}

TEST(GltfImport, AFileWithNoTrianglesIsRefused) {
  const auto        folder = testFolder("points");
  std::vector<char> bin;
  append<float>(bin, {0, 0, 0, 1, 0, 0, 0, 1, 0});
  std::ofstream(folder / "points.bin", std::ios::binary).write(bin.data(), std::streamsize(bin.size()));
  write(folder / "points.gltf", R"({
  "asset": {"version": "2.0"},
  "buffers": [{"uri": "points.bin", "byteLength": 36}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "mode": 0}]}],
  "nodes": [{"mesh": 0}],
  "scenes": [{"nodes": [0]}]
})");
  const auto result = importGltf(folder / "points.gltf");
  EXPECT_FALSE(result.ok());
  EXPECT_NE(result.error.find("triangles"), std::string::npos) << result.error;

  // lights with nothing to light
  write(folder / "lights.gltf", R"({
  "asset": {"version": "2.0"},
  "extensionsUsed": ["KHR_lights_punctual"],
  "extensions": {"KHR_lights_punctual": {"lights": [{"type": "point", "intensity": 5}]}},
  "nodes": [{"extensions": {"KHR_lights_punctual": {"light": 0}}}],
  "scenes": [{"nodes": [0]}]
})");
  const auto lights = importGltf(folder / "lights.gltf");
  EXPECT_FALSE(lights.ok());
  EXPECT_NE(lights.error.find("triangles"), std::string::npos) << lights.error;
}

TEST(GltfImport, ATextureWhoseKtx2CantBeReadFallsBackToItsPngAndBadCoordinatesAreANote) {
  const auto        folder = testFolder("fallback");
  std::vector<char> bin;
  append<float>(bin, {0, 0, 0, 1, 0, 0, 0, 1, 0});  // a triangle
  append<float>(bin, {0, 0, 1, 0});                 // two texture coordinates, one short
  std::ofstream(folder / "tri.bin", std::ios::binary).write(bin.data(), std::streamsize(bin.size()));
  write(folder / "broken.ktx2",
        "\xAB"
        "KTX ");  // a KTX's identifier and nothing after it
  const std::array<uint8_t, 16> pixels = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
  ASSERT_NE(stbi_write_png((folder / "plain.png").string().c_str(), 2, 2, 4, pixels.data(), 2 * 4), 0);
  write(folder / "tri.gltf", R"({
  "asset": {"version": "2.0"},
  "extensionsUsed": ["KHR_texture_basisu"],
  "buffers": [{"uri": "tri.bin", "byteLength": 52}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}, {"buffer": 0, "byteOffset": 36, "byteLength": 16}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
                {"bufferView": 1, "componentType": 5126, "count": 2, "type": "VEC2"}],
  "images": [{"uri": "broken.ktx2", "mimeType": "image/ktx2"}, {"uri": "plain.png", "mimeType": "image/png"}],
  "textures": [{"source": 1, "extensions": {"KHR_texture_basisu": {"source": 0}}}],
  "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "TEXCOORD_0": 1}, "material": 0}]}],
  "nodes": [{"mesh": 0}],
  "scenes": [{"nodes": [0]}]
})");
  const auto result = importGltf(folder / "tri.gltf");
  ASSERT_TRUE(result.ok()) << result.error;
  ASSERT_EQ(result.model.images.size(), 1u);
  EXPECT_EQ(result.model.images[0]->width, 2u);  // the PNG's
  EXPECT_EQ(result.model.materials[0].baseColorTexture.image, 0u);
  EXPECT_TRUE(result.model.vertices[0].vertices.texCoords.empty());
  auto noted = [&](std::string_view what) {
    return std::ranges::any_of(result.notes,
                               [&](const std::string& note) { return note.find(what) != std::string::npos; });
  };
  EXPECT_TRUE(noted("in place of image 0")) << testing::PrintToString(result.notes);
  EXPECT_TRUE(noted("TEXCOORD_0")) << testing::PrintToString(result.notes);
}

TEST(GltfImport, AMaterialsSpecularAndIndexComeInItsColourMapAsColourAndItsWeightAsData) {
  const auto        folder = testFolder("specular");
  std::vector<char> bin;
  append<float>(bin, {0, 0, 0, 1, 0, 0, 0, 1, 0});
  append<float>(bin, {0, 0, 1, 0, 0, 1});
  std::ofstream(folder / "tri.bin", std::ios::binary).write(bin.data(), std::streamsize(bin.size()));
  const std::array<uint8_t, 4> grey = {128, 128, 128, 200};
  ASSERT_NE(stbi_write_png((folder / "grey.png").string().c_str(), 1, 1, 4, grey.data(), 4), 0);
  write(folder / "tri.gltf", R"({
  "asset": {"version": "2.0"},
  "extensionsUsed": ["KHR_materials_specular", "KHR_materials_ior"],
  "buffers": [{"uri": "tri.bin", "byteLength": 60}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}, {"buffer": 0, "byteOffset": 36, "byteLength": 24}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
                {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC2"}],
  "images": [{"uri": "grey.png"}],
  "textures": [{"source": 0}],
  "materials": [{}, {"extensions": {
    "KHR_materials_specular": {"specularFactor": 0.3, "specularColorFactor": [1, 0.5, 0.25],
                               "specularTexture": {"index": 0}, "specularColorTexture": {"index": 0}},
    "KHR_materials_ior": {"ior": 1.4}}}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "TEXCOORD_0": 1}, "material": 1}]}],
  "nodes": [{"mesh": 0}],
  "scenes": [{"nodes": [0]}]
})");
  const auto result = importGltf(folder / "tri.gltf");
  ASSERT_TRUE(result.ok()) << result.error;
  const auto& materials = result.model.materials;
  ASSERT_EQ(materials.size(), 2u);
  EXPECT_FLOAT_EQ(materials[0].specular, 1.0f);  // glTF's own reflection
  EXPECT_EQ(materials[0].specularColor, glm::vec3(1.0f));
  EXPECT_FLOAT_EQ(materials[0].ior, 1.5f);
  EXPECT_FALSE(materials[0].specularTexture.image);
  EXPECT_FLOAT_EQ(materials[1].specular, 0.3f);
  EXPECT_EQ(materials[1].specularColor, glm::vec3(1.0f, 0.5f, 0.25f));
  EXPECT_FLOAT_EQ(materials[1].ior, 1.4f);
  // the one image read twice: as data for the weight, as colour for the colour
  ASSERT_TRUE(materials[1].specularTexture.image && materials[1].specularColorTexture.image);
  ASSERT_EQ(result.model.images.size(), 2u);
  EXPECT_NE(result.model.images[*materials[1].specularTexture.image]->format,
            result.model.images[*materials[1].specularColorTexture.image]->format);
}

TEST(GltfImport, FigureViewersSecondSpecularLobeComesInWithItsMapsWhichFastgltfDoesntRead) {
  const auto        folder = testFolder("specular2");
  std::vector<char> bin;
  append<float>(bin, {0, 0, 0, 1, 0, 0, 0, 1, 0});
  append<float>(bin, {0, 0, 1, 0, 0, 1});
  std::ofstream(folder / "tri.bin", std::ios::binary).write(bin.data(), std::streamsize(bin.size()));
  const std::array<uint8_t, 4> grey = {128, 128, 128, 255};
  ASSERT_NE(stbi_write_png((folder / "grey.png").string().c_str(), 1, 1, 4, grey.data(), 4), 0);
  write(folder / "tri.gltf", R"({
  "asset": {"version": "2.0"},
  "extensionsUsed": ["FV_materials_specular2", "KHR_texture_transform"],
  "buffers": [{"uri": "tri.bin", "byteLength": 60}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}, {"buffer": 0, "byteOffset": 36, "byteLength": 24}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
                {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC2"}],
  "images": [{"uri": "grey.png"}],
  "textures": [{"source": 0}],
  "materials": [{"extras": {"fvFilm": true}},
                {"extensions": {"FV_materials_specular2": {"specular2Factor": 0.05, "specular2RoughnessFactor": 0.25,
                   "specular2Texture": {"index": 0},
                   "specular2RoughnessTexture": {"index": 0, "extensions": {"KHR_texture_transform": {"scale": [2, 3], "rotation": 0.5}}}}}},
                {"extensions": {"FV_materials_specular2": {}}}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "TEXCOORD_0": 1}, "material": 1}]}],
  "nodes": [{"mesh": 0}],
  "scenes": [{"nodes": [0]}]
})");
  const auto result = importGltf(folder / "tri.gltf");
  ASSERT_TRUE(result.ok()) << result.error;
  const auto& materials = result.model.materials;
  ASSERT_EQ(materials.size(), 3u);
  EXPECT_TRUE(materials[0].film);                 // extras come through the same reading
  EXPECT_FLOAT_EQ(materials[0].specular2, 0.0f);  // none
  EXPECT_FALSE(materials[0].specular2Texture.image);
  EXPECT_FLOAT_EQ(materials[1].specular2, 0.05f);
  EXPECT_FLOAT_EQ(materials[1].specular2Roughness, 0.25f);
  EXPECT_TRUE(materials[1].specular2Texture.image);
  ASSERT_TRUE(materials[1].specular2RoughnessTexture.image);
  EXPECT_EQ(materials[1].specular2RoughnessTexture.scale, glm::vec2(2.0f, 3.0f));
  EXPECT_FLOAT_EQ(materials[1].specular2RoughnessTexture.rotation, 0.5f);
  EXPECT_FLOAT_EQ(materials[2].specular2, 0.0f);  // the old renderer's defaults for fields left out
  EXPECT_FLOAT_EQ(materials[2].specular2Roughness, 0.0f);
}

TEST(GltfImport, ANormalMapsVerticesGetTangentsUnlessTheFileGivesThem) {
  const auto        folder = testFolder("tangents");
  std::vector<char> bin;
  append<float>(bin, {0, 0, 0, 1, 0, 0, 0, 1, 0});           // a triangle in the xy-plane
  append<float>(bin, {0, 0, 1, 0, 0, 1, 0, 0, 1});           // facing +z
  append<float>(bin, {0, 0, -1, 0, 0, 1});                   // u along -x, v along y: a mirrored map
  append<float>(bin, {0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1});  // the file's own tangents, along y
  std::ofstream(folder / "tri.bin", std::ios::binary).write(bin.data(), std::streamsize(bin.size()));
  const std::array<uint8_t, 4> flat = {128, 128, 255, 255};
  ASSERT_NE(stbi_write_png((folder / "flat.png").string().c_str(), 1, 1, 4, flat.data(), 4), 0);
  write(folder / "tri.gltf", R"({
  "asset": {"version": "2.0"},
  "buffers": [{"uri": "tri.bin", "byteLength": 144}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}, {"buffer": 0, "byteOffset": 36, "byteLength": 36},
                  {"buffer": 0, "byteOffset": 72, "byteLength": 24}, {"buffer": 0, "byteOffset": 96, "byteLength": 48}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
                {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"},
                {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC2"},
                {"bufferView": 3, "componentType": 5126, "count": 3, "type": "VEC4"}],
  "images": [{"uri": "flat.png"}],
  "textures": [{"source": 0}],
  "materials": [{"normalTexture": {"index": 0, "scale": 0.5}}, {}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "material": 0},
                             {"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2, "TANGENT": 3}, "material": 0},
                             {"attributes": {"POSITION": 0, "TEXCOORD_0": 2}, "material": 1}]}],
  "nodes": [{"mesh": 0}],
  "scenes": [{"nodes": [0]}]
})");
  const auto result = importGltf(folder / "tri.gltf");
  ASSERT_TRUE(result.ok()) << result.error;
  const auto& material = result.model.materials[0];
  EXPECT_EQ(material.normalTexture.image, 0u);
  EXPECT_FLOAT_EQ(material.normalScale, 0.5f);
  ASSERT_EQ(result.model.vertices.size(), 3u);
  const auto& made  = result.model.vertices[0].vertices.tangents;
  const auto& given = result.model.vertices[1].vertices.tangents;
  ASSERT_EQ(made.size(), 3u);
  EXPECT_NEAR(made[0].x, -1.0f, 1e-5f);  // along u, which runs along -x
  EXPECT_EQ(made[0].w, 1.0f);            // mirrored: v falls along -y, where cross(+z, -x) points
  ASSERT_EQ(given.size(), 3u);
  EXPECT_EQ(given[0], glm::vec4(0, 1, 0, 1));                       // the file's, as it has them
  EXPECT_TRUE(result.model.vertices[2].vertices.tangents.empty());  // no normal map reads it
}

TEST(GltfImport, ASeeThroughWeavesVerticesGetTangentsWithoutANormalMap) {
  // a weave's warp runs along its tangents (woven_opacity.h); an opaque weave's threads are never
  // seen, so it reads none
  const auto   folder = testFolder("woven");
  GltfBuilder  gltf;
  const size_t sheer  = gltf.positions({0, 0, 0, 1, 0, 0, 0, 1, 0});
  const size_t solid  = gltf.positions({0, 0, 1, 1, 0, 1, 0, 1, 1});
  const size_t uv     = gltf.add<float>({0, 0, 1, 0, 0, 1}, 5126, "VEC2");
  const size_t normal = gltf.add<float>({0, 0, 1, 0, 0, 1, 0, 0, 1}, 5126, "VEC3");
  const auto   path   = gltf.save(folder / "woven.gltf", std::format(R"("materials": [
    {{"alphaMode": "BLEND", "extras": {{"fvWoven": true}}}}, {{"extras": {{"fvWoven": true}}}}],
  "meshes": [{{"primitives": [{{"attributes": {{"POSITION": {0}, "NORMAL": {3}, "TEXCOORD_0": {2}}}, "material": 0}},
                              {{"attributes": {{"POSITION": {1}, "NORMAL": {3}, "TEXCOORD_0": {2}}}, "material": 1}}]}}],
  "nodes": [{{"mesh": 0}}],
  "scenes": [{{"nodes": [0]}}])",
                                                                     sheer, solid, uv, normal));
  const auto   result = importGltf(path);
  ASSERT_TRUE(result.ok()) << result.error;
  ASSERT_EQ(result.model.vertices.size(), 2u);
  EXPECT_EQ(result.model.vertices[0].vertices.tangents.size(), 3u);
  EXPECT_TRUE(result.model.vertices[1].vertices.tangents.empty());
}

TEST(GltfImport, AMaterialsAlphaModeAndCutoffComeInAndFigureViewersFilmAndWeaveToo) {
  const auto        folder = testFolder("alpha");
  std::vector<char> bin;
  append<float>(bin, {0, 0, 0, 1, 0, 0, 0, 1, 0});
  std::ofstream(folder / "tri.bin", std::ios::binary).write(bin.data(), std::streamsize(bin.size()));
  write(folder / "tri.gltf", R"({
  "asset": {"version": "2.0"},
  "buffers": [{"uri": "tri.bin", "byteLength": 36}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]}],
  "materials": [{}, {"alphaMode": "MASK", "alphaCutoff": 0.25}, {"alphaMode": "BLEND", "extras": {"fvFilm": true, "fvId": 7}},
                {"alphaMode": "BLEND", "extras": {"fvFilm": false, "fvWoven": true}}, {"extras": {"fvWoven": "yes"}}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
  "nodes": [{"mesh": 0}],
  "scenes": [{"nodes": [0]}]
})");
  const auto result = importGltf(folder / "tri.gltf");
  ASSERT_TRUE(result.ok()) << result.error;
  using Alpha           = fv::scene::Material::Alpha;
  const auto& materials = result.model.materials;
  ASSERT_EQ(materials.size(), 5u);
  EXPECT_EQ(materials[0].alpha, Alpha::Opaque);  // glTF's defaults
  EXPECT_FLOAT_EQ(materials[0].alphaCutoff, 0.5f);
  EXPECT_FALSE(materials[0].film);
  EXPECT_FALSE(materials[0].woven);
  EXPECT_EQ(materials[1].alpha, Alpha::Mask);
  EXPECT_FLOAT_EQ(materials[1].alphaCutoff, 0.25f);
  EXPECT_EQ(materials[2].alpha, Alpha::Blend);
  EXPECT_TRUE(materials[2].film);
  EXPECT_FALSE(materials[2].woven);
  EXPECT_FALSE(materials[3].film);
  EXPECT_TRUE(materials[3].woven);
  EXPECT_FALSE(materials[4].woven);  // not a bool: as if it weren't there
}

TEST(GltfImport, ItsLightsStandAtTheirNodesWithTheirSizesAndItsEmissionComesInWithItsStrength) {
  const auto        folder = testFolder("lights");
  std::vector<char> bin;
  append<float>(bin, {0, 0, 0, 1, 0, 0, 0, 1, 0});
  std::ofstream(folder / "lit.bin", std::ios::binary).write(bin.data(), std::streamsize(bin.size()));
  write(folder / "lit.gltf", R"({
  "asset": {"version": "2.0"},
  "extensionsUsed": ["KHR_lights_punctual", "KHR_materials_emissive_strength"],
  "extensions": {"KHR_lights_punctual": {"lights": [
    {"type": "spot", "color": [1, 0.5, 0], "intensity": 20, "spot": {"innerConeAngle": 0.1, "outerConeAngle": 0.6}, "extras": {"radius": 0.105}},
    {"type": "directional", "intensity": 3, "extras": {"radius": 696000}},
    {"type": "point", "intensity": 5}]}},
  "buffers": [{"uri": "lit.bin", "byteLength": 36}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]}],
  "materials": [{"emissiveFactor": [1, 0.5, 0.25], "extensions": {"KHR_materials_emissive_strength": {"emissiveStrength": 4}}}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
  "nodes": [{"mesh": 0, "children": [1]}, {"translation": [0, 2, 0], "extensions": {"KHR_lights_punctual": {"light": 0}}},
            {"extensions": {"KHR_lights_punctual": {"light": 1}}}, {"extensions": {"KHR_lights_punctual": {"light": 2}}}],
  "scenes": [{"nodes": [0, 2, 3]}]
})");
  const auto result = importGltf(folder / "lit.gltf");
  ASSERT_TRUE(result.ok()) << result.error;
  const auto& model = result.model;
  EXPECT_EQ(model.materials[0].emissive, glm::vec3(4, 2, 1));
  EXPECT_FLOAT_EQ(model.materials[0].emissiveStrength, 4.0f);  // the Material tab's power
  ASSERT_EQ(model.lights.size(), 3u);
  using Type       = fv::scene::Light::Type;
  const auto& spot = model.lights[0];
  EXPECT_EQ(spot.light.type, Type::Spot);
  EXPECT_EQ(spot.light.color, glm::vec3(1, 0.5f, 0));
  EXPECT_FLOAT_EQ(spot.light.intensity, 20.0f);
  EXPECT_FLOAT_EQ(spot.light.size, 0.105f);
  EXPECT_FLOAT_EQ(spot.light.innerCone, 0.1f);
  EXPECT_FLOAT_EQ(spot.light.outerCone, 0.6f);
  EXPECT_EQ(model.nodes[spot.node].name, model.nodes[1].name);
  EXPECT_EQ(model.nodes[spot.node].parent, std::optional<uint32_t>(0u));
  // a directional light's radius is a sun's at the sun's distance: the sun's own is about a quarter degree
  EXPECT_EQ(model.lights[1].light.type, Type::Directional);
  EXPECT_NEAR(model.lights[1].light.size, 0.004652f, 1e-5f);
  EXPECT_EQ(model.lights[2].light.size, 0.0f);  // none given
  fv::scene::RenderScene drawn;
  fv::scene::flatten(model, {}, glm::mat4(1.0f), drawn);
  ASSERT_EQ(drawn.lights.size(), 3u);
  EXPECT_EQ(drawn.lights[0].position, glm::vec3(0, 2, 0));
}

TEST(GltfImport, AnIesLightIsAPointShapedByItsProfileInPlaceOfTheNodesKhrLight) {
  const auto        folder = testFolder("lights_ies");
  std::vector<char> bin;
  append<float>(bin, {0, 0, 0, 1, 0, 0, 0, 1, 0});
  std::ofstream(folder / "lit.bin", std::ios::binary).write(bin.data(), std::streamsize(bin.size()));
  // a web lighting straight down and half as much sideways, nothing up; and one of no light at all
  write(folder / "down.ies", "IESNA:LM-63-2002\nTILT=NONE\n1 1000 1 3 1 1 2 0 0 0\n1 1 10\n0 90 180\n0\n100 50 0\n");
  write(folder / "dark.ies", "IESNA:LM-63-2002\nTILT=NONE\n1 1000 1 3 1 1 2 0 0 0\n1 1 10\n0 90 180\n0\n0 0 0\n");
  write(folder / "lit.gltf", R"({
  "asset": {"version": "2.0"},
  "extensionsUsed": ["KHR_lights_punctual", "EXT_lights_ies"],
  "extensions": {"KHR_lights_punctual": {"lights": [{"type": "spot", "intensity": 20, "spot": {"outerConeAngle": 0.5}}]},
                 "EXT_lights_ies": {"lights": [{"uri": "down.ies"}, {"uri": "missing.ies"}, {"uri": "dark.ies"}]}},
  "buffers": [{"uri": "lit.bin", "byteLength": 36}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
  "nodes": [{"mesh": 0},
            {"extensions": {"KHR_lights_punctual": {"light": 0}, "EXT_lights_ies": {"light": 0, "multiplier": 300, "color": [1, 0.8, 0.6]}}},
            {"extensions": {"KHR_lights_punctual": {"light": 0}, "EXT_lights_ies": {"light": 1, "multiplier": 40}}},
            {"extensions": {"KHR_lights_punctual": {"light": 0}, "EXT_lights_ies": {"light": 2, "multiplier": 40}}}],
  "scenes": [{"nodes": [0, 1, 2, 3]}]
})");
  const auto result = importGltf(folder / "lit.gltf");
  ASSERT_TRUE(result.ok()) << result.error;
  const auto& lights = result.model.lights;
  ASSERT_EQ(lights.size(), 2u);  // the dark web's lamp gives none
  using Type        = fv::scene::Light::Type;
  const auto& shown = lights[0].light;
  EXPECT_EQ(shown.type, Type::Point);
  EXPECT_FLOAT_EQ(shown.intensity, 300.0f);  // its peak's candela
  EXPECT_EQ(shown.color, glm::vec3(1, 0.8f, 0.6f));
  ASSERT_TRUE(shown.profile);
  EXPECT_EQ(shown.profile->name, "down.ies");
  EXPECT_FLOAT_EQ(shown.profile->samples[0], 1.0f);
  EXPECT_NEAR(shown.profile->samples[90], 0.5f, 1e-6f);
  EXPECT_FLOAT_EQ(shown.profile->samples[180], 0.0f);
  // a profile that can't be read leaves its light shining evenly at its multiplier, as the old renderer's
  // did, the node's KHR light still unused; and says so, as it says the dark one is dark
  EXPECT_EQ(lights[1].light.type, Type::Point);
  EXPECT_FLOAT_EQ(lights[1].light.intensity, 40.0f);
  EXPECT_FALSE(lights[1].light.profile);
  const auto said = [&](std::string_view what) {
    return std::ranges::any_of(result.notes,
                               [&](const std::string& note) { return note.find(what) != std::string::npos; });
  };
  EXPECT_TRUE(said("missing.ies"));
  EXPECT_TRUE(said("dark.ies"));
}

TEST(GltfImport, PrimitivesThatReadTheSameVerticesShareThemAndASkinMakesItsOwn) {
  // one mesh of three primitives over four vertices: two read POSITION and NORMAL, as a glTF
  // exporter writes a mesh of several materials; the third reads POSITION alone. A skinned node and a
  // plain one both use it.
  const auto   folder = testFolder("shared");
  GltfBuilder  gltf;
  const size_t positions = gltf.positions({0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0});
  const size_t normals   = gltf.add<float>({0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1}, 5126, "VEC3");
  const size_t first     = gltf.add<uint16_t>({0, 1, 2}, 5123, "SCALAR");
  const size_t second    = gltf.add<uint16_t>({0, 2, 3}, 5123, "SCALAR");
  const size_t joints    = gltf.add<uint16_t>({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 5123, "VEC4");
  const size_t weights   = gltf.add<float>({1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, 5126, "VEC4");
  const auto path = gltf.save(folder / "shared.gltf", std::format(R"("meshes": [{{"primitives": [
    {{"attributes": {{"POSITION": {0}, "NORMAL": {1}, "JOINTS_0": {4}, "WEIGHTS_0": {5}}}, "indices": {2}}},
    {{"attributes": {{"POSITION": {0}, "NORMAL": {1}, "JOINTS_0": {4}, "WEIGHTS_0": {5}}}, "indices": {3}}},
    {{"attributes": {{"POSITION": {0}, "JOINTS_0": {4}, "WEIGHTS_0": {5}}}, "indices": {3}}}]}}],
  "skins": [{{"joints": [2]}}],
  "nodes": [{{"mesh": 0}}, {{"mesh": 0, "skin": 0}}, {{"translation": [0, 0, 7]}}],
  "scenes": [{{"nodes": [0, 1, 2]}}])",
                                                                  positions, normals, first, second, joints, weights));
  const auto result = importGltf(path);
  ASSERT_TRUE(result.ok()) << result.error;
  const fv::scene::RenderScene scene = drawn(result);
  ASSERT_EQ(scene.parts.size(), 6u);     // three primitives, plain and skinned
  ASSERT_EQ(scene.vertices.size(), 4u);  // with and without normals, plain and skinned
  EXPECT_TRUE(scene.firstProblem().empty()) << scene.firstProblem();
  const auto setOf = [&](size_t placement) { return scene.parts[scene.placements[placement].part].vertices; };
  EXPECT_EQ(setOf(0), setOf(1));  // the first two primitives share their vertices
  EXPECT_NE(setOf(0), setOf(2));  // the third reads no normals
  EXPECT_NE(setOf(0), setOf(3));  // the skinned node's are posed: a set of their own
  EXPECT_EQ(setOf(3), setOf(4));
  EXPECT_EQ(scene.parts[scene.placements[1].part].indices, (std::vector<uint32_t>{0, 2, 3}));
  // the skinned set, moved along Z with its joint
  EXPECT_NEAR(scene.vertices[setOf(3)].positions[2].z, 7.0f, 1e-5f);
  EXPECT_NEAR(scene.vertices[setOf(0)].positions[2].z, 0.0f, 1e-5f);
  // the bounds see each set once a transform: the plain mesh at z = 0, the skinned one at z = 7
  EXPECT_NEAR(scene.bounds().max.z, 7.0f, 1e-5f);
  EXPECT_NEAR(scene.bounds().min.z, 0.0f, 1e-5f);
}

TEST(GltfImport, ASkinnedMeshIsReadUnposedWithItsSkin) {
  const auto result = importGltf(SkinnedTriangle{}.write(testFolder("unposed")));
  ASSERT_TRUE(result.ok()) << result.error;
  const fv::scene::Model& model = result.model;
  ASSERT_EQ(model.vertices.size(), 1u);
  ASSERT_TRUE(model.vertices[0].skin);
  expectNear(model.vertices[0].vertices.positions[1], {2, 0, 0});  // as the file has it
  ASSERT_EQ(model.vertices[0].influences.size(), 1u);
  EXPECT_FLOAT_EQ(model.vertices[0].influences[0].weights[2].y, 0.25f);

  // its joints are nodes, each parent before its children; the mesh's node is one too
  const fv::scene::Skin& skin = model.skins[*model.vertices[0].skin];
  ASSERT_EQ(skin.joints.size(), 2u);
  EXPECT_EQ(model.nodes[skin.joints[0]].name, "root");
  EXPECT_EQ(model.nodes[skin.joints[1]].name, "arm");
  EXPECT_EQ(model.nodes[skin.joints[1]].parent, skin.joints[0]);
  EXPECT_EQ(model.nodes.size(), 3u);
  EXPECT_TRUE(model.firstProblem().empty()) << model.firstProblem();
}

TEST(GltfImport, ASkinnedMeshIsPosedByItsJointsAndNotItsNode) {
  const auto result = importGltf(SkinnedTriangle{}.write(testFolder("skinned")));
  ASSERT_TRUE(result.ok()) << result.error;
  const fv::scene::RenderScene scene = drawn(result);
  ASSERT_EQ(scene.placements.size(), 1u);
  EXPECT_TRUE(near(scene.placements[0].toWorld, glm::mat4(1.0f)));  // posed into the world: the node's x = 100 ignored
  const auto& posed = scene.vertices[scene.parts[scene.placements[0].part].vertices];

  // the root's vertex moves with it; the arm's, from x = 2, is a unit past the arm's pivot, turned to
  // point along Y; the blend is three quarters of the root's (0, 1, 1) and a quarter of the arm's (0, -1, 1)
  expectNear(posed.positions[0], {0, 0, 1});
  expectNear(posed.positions[1], {1, 1, 1});
  expectNear(posed.positions[2], {0, 0.5f, 1});
  // normals turn with their joints: the arm's +X becomes +Y, and a turn about Z leaves +Z alone
  expectNear(posed.normals[0], {0, 0, 1});
  expectNear(posed.normals[1], {0, 1, 0});
  expectNear(posed.normals[2], {0, 0, 1});
}

TEST(GltfImport, SkinWeightsAreSharesAndAVertexWithoutWeightsStaysPut) {
  SkinnedTriangle triangle;
  triangle.joints   = {0, 9, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0};               // joint 9 doesn't exist, but has no weight
  triangle.weights  = {0, 0, 0, 0, 0.5f, 0, 0, 0, 0.375f, 0.125f, 0, 0};  // none, half, and half of the usual
  const auto result = importGltf(triangle.write(testFolder("weights")));
  ASSERT_TRUE(result.ok()) << result.error;
  const fv::scene::RenderScene scene = drawn(result);
  const auto&                  posed = scene.vertices[0];
  expectNear(posed.positions[0], {0, 0, 0});  // where the file put it, not collapsed onto the origin of a joint
  expectNear(posed.normals[0], {0, 0, 1});
  expectNear(posed.positions[1], {1, 1, 1});
  expectNear(posed.positions[2], {0, 0.5f, 1});
}

TEST(GltfImport, EverySetOfInfluencesPosesAndEightBitWeightsAreFractions) {
  SkinnedTriangle triangle;
  triangle.weights  = {1, 0, 0, 0, 1, 0, 0, 0, 0.8f, 0, 0, 0};
  triangle.joints1  = {0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0};
  triangle.weights1 = {0, 0, 0, 0, 0, 0, 0, 0, 51, 0, 0, 0};  // 51 / 255 = 0.2 of the arm's
  const auto result = importGltf(triangle.write(testFolder("second_set")));
  ASSERT_TRUE(result.ok()) << result.error;
  expectNear(drawn(result).vertices[0].positions[2], {0, 0.6f, 1});  // 0.8 of (0, 1, 1) and 0.2 of (0, -1, 1)
}

TEST(GltfImport, AVertexWeightedToAJointTheSkinHasNotIsRefused) {
  SkinnedTriangle triangle;
  triangle.joints   = {0, 0, 0, 0, 7, 0, 0, 0, 0, 1, 0, 0};
  const auto result = importGltf(triangle.write(testFolder("bad_joint")));
  EXPECT_FALSE(result.ok());
  EXPECT_NE(result.error.find("joint 7"), std::string::npos) << result.error;
}

TEST(GltfImport, AHiddenJointStillPosesItsSkin) {
  SkinnedTriangle triangle;
  triangle.rootHidden = true;  // and with it the arm, its child
  const auto result   = importGltf(triangle.write(testFolder("hidden_joint")));
  ASSERT_TRUE(result.ok()) << result.error;
  ASSERT_EQ(result.model.placements.size(), 1u);
  expectNear(drawn(result).vertices[0].positions[1], {1, 1, 1});
}

TEST(GltfImport, AHiddenNodeIsLeftOutWithEverythingBelowIt) {
  const auto   folder = testFolder("hidden");
  GltfBuilder  gltf;
  const size_t positions = gltf.positions({0, 0, 0, 1, 0, 0, 0, 1, 0});
  const auto   path      = gltf.save(folder / "hidden.gltf", std::format(R"("extensionsUsed": ["KHR_node_visibility"],
  "meshes": [{{"primitives": [{{"attributes": {{"POSITION": {}}}}}]}}],
  "nodes": [
    {{"mesh": 0}},
    {{"mesh": 0, "children": [2], "extensions": {{"KHR_node_visibility": {{"visible": false}}}}}},
    {{"mesh": 0, "translation": [0, 0, 5]}}],
  "scenes": [{{"nodes": [0, 1]}}])",
                                                                         positions));
  const auto   result    = importGltf(path);
  ASSERT_TRUE(result.ok()) << result.error;
  EXPECT_EQ(result.model.placements.size(), 1u);  // node 0's; node 1 is hidden, and node 2 under it

  // with node 0 hidden too there is nothing to draw
  GltfBuilder  none;
  const size_t nonePositions = none.positions({0, 0, 0, 1, 0, 0, 0, 1, 0});
  const auto nothing = importGltf(none.save(folder / "none.gltf", std::format(R"("extensionsUsed": ["KHR_node_visibility"],
  "meshes": [{{"primitives": [{{"attributes": {{"POSITION": {}}}}}]}}],
  "nodes": [{{"mesh": 0, "extensions": {{"KHR_node_visibility": {{"visible": false}}}}}}],
  "scenes": [{{"nodes": [0]}}])",
                                                                              nonePositions)));
  EXPECT_FALSE(nothing.ok());
  EXPECT_NE(nothing.error.find("visible"), std::string::npos) << nothing.error;
}

TEST(GltfImport, ANodeHierarchyThatIsntATreeIsRefused) {
  const auto folder = testFolder("not_a_tree");
  auto       import = [&](std::string_view name, std::string_view nodes) {
    GltfBuilder  gltf;
    const size_t positions = gltf.positions({0, 0, 0, 1, 0, 0, 0, 1, 0});
    return importGltf(gltf.save(folder / name, std::format(R"("meshes": [{{"primitives": [{{"attributes": {{"POSITION": {}}}}}]}}],
  "nodes": [{}])",
                                                           positions, nodes)));
  };
  const auto cycle = import("cycle.gltf", R"({"mesh": 0, "children": [1]}, {"children": [0]})");
  EXPECT_FALSE(cycle.ok());
  EXPECT_NE(cycle.error.find("its own ancestor"), std::string::npos) << cycle.error;
  const auto twoParents = import("two_parents.gltf", R"({"children": [2]}, {"children": [2]}, {"mesh": 0})");
  EXPECT_FALSE(twoParents.ok());
  EXPECT_NE(twoParents.error.find("two parents"), std::string::npos) << twoParents.error;
}

TEST(GltfImport, AnAnimationIsAClipOfItsNodesChannelsByTheModelsNodes) {
  const auto   folder = testFolder("animation");
  GltfBuilder  gltf;
  const size_t positions = gltf.positions({0, 0, 0, 1, 0, 0, 0, 1, 0});
  // input keys from half a second to two and a half; a move along x and a turn held at each key
  const size_t times = gltf.add<float>({0.5f, 2.5f}, 5126, "SCALAR", R"(, "min": [0.5], "max": [2.5])");
  const size_t moves = gltf.add<float>({0, 0, 0, 4, 0, 0}, 5126, "VEC3");
  const size_t turns = gltf.add<float>({0, 0, 0, 1, 0, 0.7071068f, 0, 0.7071068f}, 5126, "VEC4");
  const size_t sizes = gltf.add<float>({1, 1, 1, 2, 2, 2}, 5126, "VEC3");
  const auto path = gltf.save(folder / "animated.gltf", std::format(R"("meshes": [{{"primitives": [{{"attributes": {{"POSITION": {}}}}}]}}],
  "nodes": [{{"children": [1]}}, {{"mesh": 0, "translation": [0, 1, 0]}}],
  "scenes": [{{"nodes": [0]}}],
  "animations": [
    {{"name": "Slide", "samplers": [{{"input": {}, "output": {}}}, {{"input": {}, "output": {}, "interpolation": "STEP"}}],
      "channels": [{{"sampler": 0, "target": {{"node": 1, "path": "translation"}}}}, {{"sampler": 1, "target": {{"node": 1, "path": "rotation"}}}}]}},
    {{"samplers": [{{"input": {}, "output": {}}}], "channels": [{{"sampler": 0, "target": {{"node": 0, "path": "scale"}}}}]}}])",
                                                                    positions, times, moves, times, turns, times, sizes));
  const auto result = importGltf(path);
  ASSERT_TRUE(result.ok()) << result.error;
  // the second, of no name, named by its place
  ASSERT_EQ(result.model.clips.size(), 2u);
  EXPECT_EQ(result.model.clips[1].name, "Clip 2");
  EXPECT_EQ(result.model.clips[1].channels[0].path, fv::scene::ClipPath::Scale);
  const fv::scene::Clip& clip = result.model.clips[0];
  EXPECT_EQ(clip.name, "Slide");
  EXPECT_FLOAT_EQ(clip.start, 0.5f);
  EXPECT_FLOAT_EQ(clip.end, 2.5f);
  ASSERT_EQ(clip.channels.size(), 2u);
  EXPECT_EQ(clip.channels[1].interpolation, fv::scene::ClipInterpolation::Step);
  // a second in, of two: halfway along x (the channel's move in place of its rest's), the turn not yet
  // taken (a step), its scale its rest's
  const fv::scene::NodePose pose = clipPose(result.model, clip, 1.0f);
  ASSERT_EQ(pose.size(), 2u);
  EXPECT_NEAR(pose[1][3].x, 2.0f, 1e-5f);
  EXPECT_NEAR(pose[1][3].y, 0.0f, 1e-5f);
  EXPECT_NEAR(pose[1][0].x, 1.0f, 1e-5f);
  // at its end the turn is taken: a quarter turn about y
  EXPECT_NEAR(clipPose(result.model, clip, 2.0f)[1][0].z, -1.0f, 1e-5f);
}

TEST(GltfImport, EveryAnimationIsAClipInItsPlaceAndOneFastgltfWouldRefuseDoesntRefuseTheFile) {
  const auto   folder = testFolder("animation-faults");
  GltfBuilder  gltf;
  const size_t positions = gltf.positions({0, 0, 0, 1, 0, 0, 0, 1, 0});
  const size_t times     = gltf.add<float>({0.0f, 2.0f}, 5126, "SCALAR", R"(, "min": [0], "max": [2])");
  const size_t moves     = gltf.add<float>({0, 0, 0, 4, 0, 0}, 5126, "VEC3");
  const size_t weights   = gltf.add<float>({0, 1}, 5126, "SCALAR");
  // the first moves morph weights alone, the second has no channel, the third two on one node's path (the
  // last of them wins), the fourth a channel whose keys and values don't agree
  const auto path = gltf.save(folder / "faults.gltf", std::format(R"("meshes": [{{"primitives": [{{"attributes": {{"POSITION": {}}}}}]}}],
  "nodes": [{{"mesh": 0}}],
  "scenes": [{{"nodes": [0]}}],
  "animations": [
    {{"name": "Blink", "samplers": [{{"input": {}, "output": {}}}], "channels": [{{"sampler": 0, "target": {{"node": 0, "path": "weights"}}}}]}},
    {{"name": "Empty", "samplers": [], "channels": []}},
    {{"name": "Twice", "samplers": [{{"input": {}, "output": {}}}],
      "channels": [{{"sampler": 0, "target": {{"node": 0, "path": "translation"}}}}, {{"sampler": 0, "target": {{"node": 0, "path": "translation"}}}}]}},
    {{"name": "Short", "samplers": [{{"input": {}, "output": {}}}], "channels": [{{"sampler": 0, "target": {{"node": 0, "path": "translation"}}}}]}}])",
                                                                  positions, times, weights, times, moves, times, weights));
  const auto result = importGltf(path);
  ASSERT_TRUE(result.ok()) << result.error;
  // each in the file's order, so a scene file's model.clip picks the same one the old app played
  ASSERT_EQ(result.model.clips.size(), 4u);
  const auto& clips = result.model.clips;
  EXPECT_EQ(clips[0].name, "Blink");
  EXPECT_TRUE(clips[0].channels.empty());
  EXPECT_EQ(clips[0].unplayed, 1u);
  EXPECT_FLOAT_EQ(clips[0].duration(), 2.0f);  // its weights' keys
  EXPECT_EQ(clips[1].name, "Empty");
  EXPECT_FLOAT_EQ(clips[1].duration(), 0.0f);
  EXPECT_EQ(clips[2].channels.size(), 2u);
  EXPECT_NEAR(clipPose(result.model, clips[2], 1.0f)[0][3].x, 2.0f, 1e-5f);
  EXPECT_TRUE(clips[3].channels.empty());  // left out, with a note
  EXPECT_TRUE(std::ranges::any_of(result.notes,
                                  [](const std::string& note) { return note.find("Short") != std::string::npos; }));
}
