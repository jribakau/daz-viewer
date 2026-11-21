#pragma once

#include "engine/daz/mesh.hpp"
#include "engine/scene/subdivision.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace fv::daz {

/// A polygon mesh subdivided: its refinement, and each material group's triangles of the finest
/// quads, indexing the refinement's drawn vertices
struct Subdivided {
  std::shared_ptr<scene::Subdivision> subdivision;
  std::vector<std::vector<uint32_t>>  groups;
  std::vector<uint32_t>               quadFace;  ///< each finest quad's cage polygon
};

/// `mesh` refined `levels` times as DAZ Studio subdivides a SubD figure: OpenSubdiv's Catmark scheme,
/// uniformly (the refined points, not the limit surface), its boundary edges kept sharp (DSON's
/// edges_only; `sharpCorners` sharpens a corner of one face too, edges_and_corners), and its UVs
/// refined beside it as face-varying values, linear only at their corners (FVAR_LINEAR_CORNERS_ONLY).
/// Its vertices are numbered as OpenSubdiv's Far::TopologyRefiner numbers them (at each level the
/// children of vertices, then of faces, then of edges), so what addresses a refined vertex (an HD
/// morph's detail) lines up. `groups` is the number of material groups.
Subdivided subdivide(const PolygonMesh& mesh, const UvSet* uvs, size_t groups, int levels, bool sharpCorners = false);

}  // namespace fv::daz
