#pragma once

#include "engine/scene/math.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace fv::scene {

/// A surface's look, as glTF's metallic-roughness model gives it. Only the factors for now: the
/// first image shades base colour under a fixed light.
struct Material {
  std::string name;
  glm::vec4   baseColor = glm::vec4(1.0f);
  float       metallic  = 1.0f;
  float       roughness = 1.0f;
};

/// Vertices in their own space that parts index: a glTF mesh's vertex arrays, which its primitives
/// share (a skinned mesh's posed into the world's space, once flattened: model.hpp).
struct Vertices {
  std::vector<glm::vec3> positions;
  std::vector<glm::vec3> normals;  ///< one a position, or none: then each face is shaded flat (glTF's rule)
};

/// Triangles of one material: one glTF primitive. Its indices are into a vertex set other parts may
/// share (0, 1, 2, ... where the file gives none).
struct Part {
  uint32_t              vertices = 0;  ///< the vertex set it indexes, of those beside it
  std::vector<uint32_t> indices;
  uint32_t              material = 0;

  size_t triangleCount() const { return indices.size() / 3; }
};

/// A part placed in the scene. A part placed more than once (a mesh several nodes use) is stored once.
struct Placement {
  uint32_t  part    = 0;
  glm::mat4 toWorld = glm::mat4(1.0f);
};

/// What the renderer draws: the scene's props posed and placed in the world (scene::flatten), as
/// materials, vertex sets, the parts that index them and where the parts are placed.
struct RenderScene {
  std::string            name;
  std::vector<Material>  materials;
  std::vector<Vertices>  vertices;
  std::vector<Part>      parts;
  std::vector<Placement> placements;

  /// The placed triangles' bounds in world space
  Bounds bounds() const;
  /// Triangles as drawn: a part placed twice counts twice
  uint64_t placedTriangleCount() const;
  /// What makes this scene unfit to render (an index past a part's vertices, a part or material
  /// that doesn't exist, ...), or empty when it is fine
  [[nodiscard]] std::string firstProblem() const;
};

}  // namespace fv::scene
