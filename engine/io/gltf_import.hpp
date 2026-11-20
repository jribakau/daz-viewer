#pragma once

#include "engine/scene/model.hpp"

#include <filesystem>
#include <string>

namespace fv::io {

/// What importGltf made of a file: the model, or why there is none.
struct ImportResult {
  scene::Model model;
  std::string  error;  ///< empty on success

  bool ok() const { return error.empty(); }
};

/// Reads a .gltf or .glb file (fastgltf) into a model, unposed: every node with its transform in its
/// parent, each mesh's triangle primitives as parts placed at the default scene's nodes (a mesh
/// several nodes use is read once), the skins they use with their joints' influences, and the
/// materials' metallic-roughness factors. Primitives that read the same vertex accessors share one
/// vertex set, read once; without NORMAL its faces are shaded flat. A node KHR_node_visibility hides
/// is left out with all below it. Other primitive modes are skipped. Files whose geometry needs a
/// decoder (Draco, meshopt) are refused with a reason. scene::flatten poses it for the renderer.
[[nodiscard]] ImportResult importGltf(const std::filesystem::path& path);

}  // namespace fv::io
