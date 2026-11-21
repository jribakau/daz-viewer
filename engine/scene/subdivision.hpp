#pragma once

#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace fv::scene {

/// A subdivision surface's refinement, made once from its cage (daz::subdivide): each level's vertices
/// as sums of the level before's, and what of the finest level is drawn. Subdivision is linear, so the
/// same sums refine any cage the cage's own was moved to: a posed one, a reshaped one. Detail added to
/// its levels (DAZ's HD morphs) is apart from it (SubdivisionDetail), as a figure's dials change that
/// and not this.
struct Subdivision {
  /// One level's refinement: its vertex r is the sum of weight[k] times the level before's vertex
  /// column[k], for k from rowStart[r] up to rowStart[r + 1]
  struct Stencils {
    std::vector<uint32_t> rowStart;
    std::vector<uint32_t> column;
    std::vector<float>    weight;

    size_t rows() const { return rowStart.empty() ? 0 : rowStart.size() - 1; }
  };

  uint32_t              cageCount = 0;  ///< the cage's vertices
  std::vector<Stencils> levels;         ///< the first refines the cage
  /// The finest level's faces, quads of its vertices: what its normals are made from
  std::vector<glm::uvec4> quads;
  /// What is drawn: each vertex the finest level's vertex it stands at, and its texture coordinates
  /// (none without), a vertex a side of a UV seam
  std::vector<uint32_t>  vertexOf;
  std::vector<glm::vec2> texCoords;

  /// How many vertices the finest level has
  size_t finestCount() const { return levels.empty() ? cageCount : levels.back().rows(); }
  /// What makes it unfit to refine a cage of `cageCount` vertices (a column past the level before, a
  /// quad past the finest level, ...), or empty when it is fine
  [[nodiscard]] std::string firstProblem() const;
};

/// Detail added to a subdivision's levels once each is made (DAZ's HD morphs, daz::addDetail): each
/// vertex of a level moved by an offset in a frame of the cage (frameOf), which turns as the cage's
/// faces do
struct SubdivisionDetail {
  /// One level's: vertex[i] moved by offset[i] in frames[frame[i]]
  struct Level {
    std::vector<uint32_t>  vertex;
    std::vector<uint32_t>  frame;   ///< into `frames`
    std::vector<glm::vec3> offset;  ///< along the frame's x, its normal and its -y
  };
  /// The five cage vertices a frame is made from: a face's first, second and last corners, then one of
  /// its corners and the corner before that one
  using Frame = std::array<uint32_t, 5>;

  std::vector<Frame> frames;
  std::vector<Level> levels;  ///< one a level of the subdivision's, the first's first, or fewer

  /// What makes it unfit to add to `subdivision` (detail for a level it doesn't make, a vertex or a
  /// frame it hasn't), or empty when it is fine
  [[nodiscard]] std::string firstProblem(const Subdivision& subdivision) const;
};

/// The frame of the cage face corner `frame` names in `cage`: x along the edge to the corner before,
/// n the face's normal (from its first, second and last corners), y = n x x; columns x, n and -y,
/// so a detail's offset times it is its move
glm::mat3 frameOf(std::span<const glm::vec3> cage, const SubdivisionDetail::Frame& frame);

/// `cage` refined as `subdivision` refines it, each level's `detail` (its offsets times `detailScale`)
/// added once it is made (none: without): the drawn vertices' positions, their normals (each finest
/// vertex's, its faces' areas weighting them) and their texture coordinates
Vertices refine(const Subdivision&         subdivision,
                std::span<const glm::vec3> cage,
                const SubdivisionDetail*   detail      = nullptr,
                float                      detailScale = 1.0f);

}  // namespace fv::scene
