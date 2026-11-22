#pragma once

// A kit made for a test: a folder of its own with a kit.json and small glTF plants, no network

#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party

#include <glm/glm.hpp>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace fv::plants::test {

/// A temporary folder of its own, removed with it (ctest runs test processes side by side)
struct TempDir {
  std::filesystem::path path;
  explicit TempDir(const std::string& name) {
    std::random_device random;
    path = std::filesystem::temp_directory_path() / (name + "-" + std::to_string(random()) + "-" + std::to_string(random()));
    std::filesystem::create_directories(path);
  }
  ~TempDir() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
  TempDir(const TempDir&)            = delete;
  TempDir& operator=(const TempDir&) = delete;
};

/// An environment variable's value as a path; empty where it isn't set
inline std::filesystem::path environment(const char* name) {
  char*  variable = nullptr;
  size_t length   = 0;
  if(_dupenv_s(&variable, &length, name) != 0 || !variable)
    return {};
  std::filesystem::path out(variable);  // (UTF-8: the code page every exe runs with)
  std::free(variable);
  return out;
}

inline void writeText(const std::filesystem::path& path, const std::string& text) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

inline std::string base64(const std::vector<uint8_t>& bytes) {
  static const char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string       out;
  for(size_t i = 0; i < bytes.size(); i += 3) {
    const uint32_t n = (uint32_t(bytes[i]) << 16) | (i + 1 < bytes.size() ? uint32_t(bytes[i + 1]) << 8 : 0)
                       | (i + 2 < bytes.size() ? uint32_t(bytes[i + 2]) : 0);
    out += kDigits[(n >> 18) & 63];
    out += kDigits[(n >> 12) & 63];
    out += i + 1 < bytes.size() ? kDigits[(n >> 6) & 63] : '=';
    out += i + 2 < bytes.size() ? kDigits[n & 63] : '=';
  }
  return out;
}

/// A plant of `meshes` variants, the k-th a strip of k + 1 triangles 1 m tall and `k + 1` m wide, each a
/// node of its own (the second turned and scaled, and placed off in its file as a row for show is), all of
/// one green material
inline nlohmann::json plantGltf(int meshes) {
  using Json = nlohmann::json;
  std::vector<uint8_t> buffer;
  const auto           put = [&](const void* data, size_t bytes) {
    const size_t at = buffer.size();
    buffer.insert(buffer.end(), static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + bytes);
    while(buffer.size() % 4)
      buffer.push_back(0);
    return at;
  };
  Json views = Json::array(), accessors = Json::array(), meshList = Json::array(), nodes = Json::array();
  for(int k = 0; k < meshes; k++) {
    std::vector<glm::vec3> positions;
    std::vector<uint32_t>  indices;
    for(int i = 0; i <= k + 1; i++) {
      positions.emplace_back(float(i), 0.0f, 0.0f);
      positions.emplace_back(float(i), 1.0f, 0.0f);
    }
    for(int t = 0; t <= k; t++) {
      if(t % 2 == 0)
        indices.insert(indices.end(), {uint32_t(t), uint32_t(t + 2), uint32_t(t + 1)});
      else
        indices.insert(indices.end(), {uint32_t(t + 1), uint32_t(t + 2), uint32_t(t + 3)});
    }
    const size_t p = put(positions.data(), positions.size() * sizeof(glm::vec3));
    const size_t i = put(indices.data(), indices.size() * sizeof(uint32_t));
    views.push_back({{"buffer", 0}, {"byteOffset", p}, {"byteLength", positions.size() * sizeof(glm::vec3)}});
    views.push_back({{"buffer", 0}, {"byteOffset", i}, {"byteLength", indices.size() * sizeof(uint32_t)}});
    accessors.push_back({{"bufferView", views.size() - 2},
                         {"componentType", 5126},
                         {"count", positions.size()},
                         {"type", "VEC3"},
                         {"min", {0.0, 0.0, 0.0}},
                         {"max", {double(k + 1), 1.0, 0.0}}});
    accessors.push_back({{"bufferView", views.size() - 1}, {"componentType", 5125}, {"count", indices.size()}, {"type", "SCALAR"}});
    meshList.push_back(
        {{"primitives",
          {{{"attributes", {{"POSITION", accessors.size() - 2}}}, {"indices", accessors.size() - 1}, {"material", 0}}}}});
    Json node = {{"mesh", k}, {"name", "variant " + std::to_string(k)}};
    if(k == 1) {
      node["translation"] = {5.0, 0.0, 0.0};
      node["scale"]       = {2.0, 2.0, 2.0};
    }
    nodes.push_back(node);
  }
  Json sceneNodes = Json::array();
  for(int k = 0; k < meshes; k++)
    sceneNodes.push_back(k);
  return {{"asset", {{"version", "2.0"}}},
          {"scene", 0},
          {"scenes", {{{"nodes", sceneNodes}}}},
          {"nodes", nodes},
          {"meshes", meshList},
          {"materials", {{{"name", "leaf"}, {"pbrMetallicRoughness", {{"baseColorFactor", {0.2, 0.5, 0.1, 1.0}}}}}}},
          {"accessors", accessors},
          {"bufferViews", views},
          {"buffers", {{{"byteLength", buffer.size()}, {"uri", "data:application/octet-stream;base64," + base64(buffer)}}}}};
}

/// A kit in `dir`: each role's plant of `variants` meshes, in a folder of its own as a fetched one is
inline void writeKit(const std::filesystem::path& dir, const std::vector<std::pair<std::string, int>>& roles, uint64_t recipe) {
  using Json   = nlohmann::json;
  Json plants  = Json::array();
  int  counter = 0;
  for(const auto& [role, variants] : roles) {
    const std::string name = role + "_" + std::to_string(counter++);
    writeText(dir / name / (name + ".gltf"), plantGltf(variants).dump());
    plants.push_back({{"role", role}, {"file", name + "/" + name + ".gltf"}});
  }
  const Json kit = {{"version", 1},
                    {"recipe", recipe},
                    {"plants", plants},
                    {"ground",
                     {{"meadow", {{"tile", 2.5}, {"tint", {0.17, 0.565, 0.158}}, {"albedo", {0.03, 0.058, 0.013}}}},
                      {"rock", {{"tile", 4.0}, {"diffuse", "rock/rock_diff.png"}, {"mean", {0.2, 0.1, 0.05}}}}}}};
  writeText(dir / "kit.json", kit.dump(2));
}

}  // namespace fv::plants::test
