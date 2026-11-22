#pragma once

#include "engine/scene/model.hpp"

#include <filesystem>
#include <stop_token>
#include <string>
#include <vector>

namespace fv::io {

/// What importGltf made of a file: the model, or why there is none.
struct ImportResult {
  scene::Model             model;
  std::string              error;  ///< empty on success
  std::vector<std::string> notes;  ///< what was left out of a model that loaded (an image it couldn't decode)

  bool ok() const { return error.empty(); }
};

/// Reads a .gltf or .glb file (fastgltf) into a model, unposed: every node with its transform in its
/// parent, each mesh's triangle primitives as parts placed at the default scene's nodes (a mesh
/// several nodes use is read once), the skins they use with their joints' influences, and the
/// materials' metallic-roughness factors and textures, with the images they read decoded
/// (decodeImage; a texture's KHR_texture_basisu image before its own) and TEXCOORD_0. Primitives
/// that read the same vertex accessors share one vertex set, read once; without NORMAL its faces are
/// shaded flat. A texture is read through TEXCOORD_0 whatever set it names; an image that can't be
/// decoded leaves its textures out, said in the notes. KHR_lights_punctual's lights are read, and
/// EXT_lights_ies's in place of a node's KHR one: a point of its multiplier's candela at its profile's
/// peak, shaped by it (scene::Light::profile); even where its profile can't be read, dark where it gives
/// no light (the old renderer's). A node KHR_node_visibility hides
/// is left out with all below it. Other primitive modes are skipped. Files whose geometry needs a
/// decoder (Draco, meshopt) are refused with a reason. scene::flatten poses it for the renderer.
/// `stop` stops it where it next looks (before each vertex set, part or image it reads), which then
/// throws core::Cancelled.
[[nodiscard]] ImportResult importGltf(const std::filesystem::path& path, std::stop_token stop = {});

}  // namespace fv::io
