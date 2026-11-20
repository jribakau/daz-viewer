#pragma once

#include "engine/scene/scene.hpp"

#include <filesystem>
#include <string>

namespace fv::io {

/// What importGltf made of a file: the scene, or why there is none.
struct ImportResult
{
  scene::Scene scene;
  std::string  error;  ///< empty on success

  bool ok() const { return error.empty(); }
};

/// Reads a .gltf or .glb file (fastgltf) into a scene: the default scene's nodes with their world
/// transforms, each mesh's triangle primitives as parts (a mesh several nodes use is read once), and
/// the materials' metallic-roughness factors. Other primitive modes are skipped. Files whose geometry
/// needs a decoder (Draco, meshopt) are refused with a reason.
ImportResult importGltf(const std::filesystem::path& path);

/// Area-weighted vertex normals from a part's faces, for a file that gives none
std::vector<glm::vec3> faceNormals(const std::vector<glm::vec3>& positions, const std::vector<uint32_t>& indices);

}  // namespace fv::io
