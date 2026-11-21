#pragma once

#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace fv::daz {

/// A DSON geometry's polygons (its `polylist`): triangles and quads, a few with more corners, each in
/// a material group
struct PolygonMesh {
  std::vector<glm::vec3> positions;     ///< as the file has them: centimetres, the figure at rest
  std::vector<uint32_t>  polygonStart;  ///< polygon i's corners are corners[polygonStart[i]] up to polygonStart[i + 1]
  std::vector<uint32_t>  corners;       ///< into positions
  std::vector<uint32_t>  materialOf;    ///< each polygon's material group

  size_t polygonCount() const { return polygonStart.empty() ? 0 : polygonStart.size() - 1; }
};

/// A UV set (`uv_set_library`): a UV a position, except at the corners its seams cut, which the
/// polygon gives one of their own (`polygon_vertex_indices`)
struct UvSet {
  std::vector<glm::vec2> uvs;
  /// a corner's UV where it isn't its position's: by polygon and position (polygon << 32 | position)
  std::unordered_map<uint64_t, uint32_t> atCorner;

  /// The UV index of `polygon`'s corner at `position`
  uint32_t of(uint32_t polygon, uint32_t position) const {
    const auto found = atCorner.find(uint64_t(polygon) << 32 | position);
    return found == atCorner.end() ? position : found->second;
  }
};

/// A mesh as the renderer draws it: vertices, and the triangles of each material group
struct TriangleMesh {
  scene::Vertices                    vertices;
  std::vector<std::vector<uint32_t>> groups;      ///< each material group's triangles, a group of polygons none
  std::vector<uint32_t>              positionOf;  ///< each vertex's position in the polygon mesh
};

/// `mesh` as triangles, its positions scaled by `scale` (centimetres to metres): a polygon fanned from
/// its first corner; a position split into a vertex for each UV it has, so each side of a seam reads
/// its own texels; each vertex's normal its position's, the polygons about it weighted by their area,
/// so a seam doesn't show in the shading. Without `uvs`, a vertex a position and no texture
/// coordinates. `groups` is the number of material groups.
TriangleMesh triangulate(const PolygonMesh& mesh, const UvSet* uvs, size_t groups, float scale);

}  // namespace fv::daz
