#pragma once

#include "engine/scene/camera.hpp"
#include "engine/scene/material_edits.hpp"
#include "engine/scene/model.hpp"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace fv::io {

/// A prop as an export takes it: its model, posed and placed as the scene draws it, with the materials
/// it is drawn with
struct ExportProp {
  std::string name;
  /// None: a prop hidden since its scene was opened, never read, which the export says it left out
  std::shared_ptr<const scene::Model> model;
  scene::NodePose                     pose;  ///< each node's transform in its parent; none: the model's own
  glm::mat4                           toWorld = glm::mat4(1.0f);
  /// What it is drawn with in place of its model's own materials (doc::PropMaterials::drawn); none: its own
  std::shared_ptr<const scene::MaterialSet> materials;
  bool settleHair = false;  ///< its dForce hair settles as it is drawn, which the file can't carry (doc::Prop::settleHair)
  bool hidden = false;      ///< written hidden (KHR_node_visibility), to be shown in the tool it is opened in
  /// Its vertex sets and lights the scene doesn't draw (a DAZ figure's worn items hidden), in order:
  /// written, but hidden as the prop's are
  std::vector<uint32_t> hiddenSets, hiddenLights;
};

/// The view an export carries as a camera, as the picture of a view `aspect` wide (width over height)
/// frames it
struct ExportCamera {
  scene::CameraView view;
  float             aspect = 1.0f;
};

/// What an export writes, counted the way the old app's dialog counted it
struct ExportStats {
  size_t   props     = 0;
  size_t   meshes    = 0;  ///< vertex sets drawn
  uint64_t triangles = 0;  ///< as drawn: a part placed twice counts twice
  size_t   materials = 0;
  size_t   images    = 0;  ///< the textures they read, each once
  size_t   joints    = 0;  ///< the skins' bones, each once a prop
  size_t   lights    = 0;
};

/// What came of an export
struct ExportResult {
  std::string              error;  ///< empty once the file is written
  std::vector<std::string> notes;  ///< what it couldn't carry over, the file written all the same
  ExportStats              stats;
  uint64_t                 bytes = 0;  ///< the file's
  /// Whether the file was written
  bool ok() const { return error.empty(); }
};

/// The textures' PNGs are made a few at a time on the process's pool (core::parallelFor's): this many
/// at most, each up to a 4K RGBA image's 64 MB of pixels while it is encoded
constexpr size_t kMostImagesEncodedAtOnce = 4;
/// A skinned vertex's most influences written: two JOINTS and WEIGHTS sets, its four largest the first
/// (what an importer that reads only JOINTS_0 takes)
constexpr size_t kMostInfluences = 8;

/// What exportGlb would write of `props`: counted from their models, nothing flattened
[[nodiscard]] ExportStats exportStats(std::span<const ExportProp> props);

/// Writes `props` to `path` as a binary glTF (.glb), as drawn (scene::flatten's vertices: a subdivision
/// surface refined, strand hair as its ribbons, a figure as shaped), each prop a node of its own placed
/// in the world with its model's nodes under it at their pose, a hidden one's hidden
/// (KHR_node_visibility). A skinned vertex set keeps its skin with its model's rest pose as its bind pose
/// (its vertices flattened at rest, each joint's inverse bind its node's place at rest), its joints at
/// their pose, so it opens posed and goes back to its rest pose to be posed again (the old app's figure
/// export): linearly (glTF's), its kMostInfluences largest weights, a subdivision surface's or a ribbon's
/// taken from its cage's. Materials as io::importGltf reads them (glTF's metallic-roughness,
/// KHR_materials_specular, _ior, _emissive_strength, KHR_texture_transform, FV_materials_specular2, extras
/// fvFilm, fvWoven and fvEmitsFrontOnly), their images as PNGs in the file (a block-compressed one
/// decoded first); the lights as KHR_lights_punctual (their size as extras.radius), a photometric web's
/// as EXT_lights_ies with its file; `camera` as a perspective camera. It is written beside `path` and
/// put in its place once whole, so a file there stays as it was when it fails; one past a GLB's 4 GB is
/// refused as soon as that is known, before its images are encoded where the geometry alone is too
/// much. `stop` stops it where it next looks, leaving no file. What it can't carry (an image of a float
/// format, dual quaternion skinning) is in the notes.
[[nodiscard]] ExportResult exportGlb(std::span<const ExportProp>        props,
                                     const std::filesystem::path&       path,
                                     const std::optional<ExportCamera>& camera = std::nullopt,
                                     std::stop_token                    stop   = {});

}  // namespace fv::io
