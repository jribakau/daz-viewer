#pragma once

#include "engine/scene/scene.hpp"

#include <filesystem>
#include <string>

namespace fv::io {

/// What importGltf made of a file: the scene, or why there is none.
struct ImportResult {
  scene::Scene scene;
  std::string  error;  ///< empty on success

  bool ok() const { return error.empty(); }
};

/// Reads a .gltf or .glb file (fastgltf) into a scene: the default scene's nodes with their world
/// transforms, each mesh's triangle primitives as parts (a mesh several nodes use is read once), and
/// the materials' metallic-roughness factors. Primitives that read the same vertex accessors share
/// one vertex set, read once; without NORMAL its faces are shaded flat. A skinned mesh is posed as
/// its joints stand, into the world; a node KHR_node_visibility hides is left out with all below it.
/// Other primitive modes are skipped. Files whose geometry needs a decoder (Draco, meshopt) are
/// refused with a reason.
[[nodiscard]] ImportResult importGltf(const std::filesystem::path& path);

}  // namespace fv::io
