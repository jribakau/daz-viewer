#include "engine/io/gltf_import.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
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
  const auto& scene = result.scene;
  EXPECT_EQ(scene.name, path.filename().string());
  ASSERT_EQ(scene.parts.size(), 2u);       // the quad's mesh is read once
  ASSERT_EQ(scene.placements.size(), 3u);  // and placed twice
  EXPECT_TRUE(scene.firstProblem().empty()) << scene.firstProblem();

  // the triangle: indices made up, normals from its face (counter-clockwise in XY: +Z)
  const auto& triangle = scene.parts[scene.placements[0].part];
  EXPECT_EQ(triangle.indices, (std::vector<uint32_t>{0, 1, 2}));
  for(const glm::vec3& n : triangle.normals)
    EXPECT_NEAR(glm::length(n - glm::vec3(0, 0, 1)), 0.0f, 1e-6f);
  EXPECT_TRUE(near(scene.placements[0].toWorld, glm::translate(glm::mat4(1.0f), glm::vec3(1, 2, 3))));

  // the quad, under a parent that scales by 2: the child's world is the parent's times its own
  EXPECT_EQ(scene.placements[1].part, scene.placements[2].part);
  const auto& quad = scene.parts[scene.placements[1].part];
  EXPECT_EQ(quad.indices, (std::vector<uint32_t>{0, 1, 2, 0, 2, 3}));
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
  EXPECT_EQ(result.scene.name, std::string(reinterpret_cast<const char*>(u8"模型.gltf")));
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
}

TEST(GltfImport, FaceNormalsWeighByAreaAndAreUnitLength) {
  // a big triangle facing +Z and a tiny one facing +X share vertex 0
  const std::vector<glm::vec3> positions = {{0, 0, 0}, {10, 0, 0}, {0, 10, 0}, {0, 0.1f, 0}, {0, 0, 0.1f}};
  const auto                   normals   = fv::io::faceNormals(positions, {0, 1, 2, 0, 3, 4});
  EXPECT_NEAR(glm::length(normals[0]), 1.0f, 1e-6f);
  EXPECT_GT(normals[0].z, 0.99f);  // the big face wins
  EXPECT_NEAR(glm::length(normals[4] - glm::vec3(1, 0, 0)), 0.0f, 1e-6f);
}
