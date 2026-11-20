#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <limits>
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

/// Triangles of one material in their own space: one glTF primitive. Every part has normals (made from
/// its faces where the file gives none) and indices (0, 1, 2, ... where it gives none).
struct Part {
  std::vector<glm::vec3> positions;
  std::vector<glm::vec3> normals;
  std::vector<uint32_t>  indices;
  uint32_t               material = 0;

  size_t triangleCount() const { return indices.size() / 3; }
};

/// A part placed in the scene. A part placed more than once (a mesh several nodes use) is stored once.
struct Placement {
  uint32_t  part    = 0;
  glm::mat4 toWorld = glm::mat4(1.0f);
};

/// An axis-aligned box; empty until a point is added.
struct Bounds {
  glm::vec3 min = glm::vec3(std::numeric_limits<float>::max());
  glm::vec3 max = glm::vec3(std::numeric_limits<float>::lowest());

  bool      empty() const { return min.x > max.x; }
  void      add(const glm::vec3& point);
  glm::vec3 center() const { return empty() ? glm::vec3(0.0f) : (min + max) * 0.5f; }
  /// Half the diagonal: a sphere about center() of this radius holds the box
  float radius() const { return empty() ? 0.0f : glm::length(max - min) * 0.5f; }
};

/// What a file brought in, ready for the renderer: materials, parts and where they are placed.
struct Scene {
  std::string            name;
  std::vector<Material>  materials;
  std::vector<Part>      parts;
  std::vector<Placement> placements;

  /// The placed triangles' bounds in world space
  Bounds bounds() const;
  /// Triangles as drawn: a part placed twice counts twice
  uint64_t placedTriangleCount() const;
  /// What makes this scene unfit to render (an index past a part's vertices, a part or material
  /// that doesn't exist, ...), or empty when it is fine
  std::string firstProblem() const;
};

}  // namespace fv::scene
