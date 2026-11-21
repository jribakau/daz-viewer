#pragma once

#include "engine/daz/dson.hpp"
#include "engine/daz/mesh.hpp"
#include "engine/daz/rig.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace fv::daz {

/// The part of a figure a bone moves: what an item wears on one leg is fitted to that leg, not the
/// other one beside it
enum class Limb : uint8_t {
  None,
  Head,
  LeftArm,
  RightArm,
  LeftHand,
  RightHand,
  LeftThigh,
  RightThigh,
  LeftShin,
  RightShin,
  LeftFoot,
  RightFoot,
};

/// The limb a bone's own name says it starts ("l_thigh", "lThighBend", "r_forearm", "head"); none for
/// the rest, which are in their parent's
Limb limbOfName(std::string_view name);
/// Each bone's limb, its own name's else its parent's (a finger's is its hand's, an eye's the head's)
std::vector<Limb> limbsOf(const Skeleton& skeleton);

/// The polygons of `mesh` as triangles of its positions, each fanned from its first corner
std::vector<glm::uvec3> trianglesOf(const PolygonMesh& mesh);

/// Where a point sits on a surface: a triangle's corners and their weights, which add up to one
struct SurfacePoint {
  glm::uvec3 corners = glm::uvec3(0);
  glm::vec3  weights = glm::vec3(0.0f);  ///< all 0 for a point bound to nothing
};

/// A surface's triangles filed in a uniform grid, for the point on it closest to another. Views the
/// positions, triangles and limbs it is given, which must outlive it.
class SurfaceIndex {
public:
  static constexpr uint32_t kNoTriangle = std::numeric_limits<uint32_t>::max();

  /// @param limbs each position's limb; empty when they have none
  SurfaceIndex(std::span<const glm::vec3> positions, std::span<const glm::uvec3> triangles, std::span<const Limb> limbs = {});

  /// The closest point found, and its triangle
  struct Hit {
    uint32_t     triangle  = kNoTriangle;
    SurfacePoint point     = {};
    float        distance2 = std::numeric_limits<float>::infinity();  ///< squared, in the positions' units
  };
  /// The point closest to `p` of the triangles `limb` may bind to: with a corner of that limb, or of
  /// none (any triangle for Limb::None). `hint`, a triangle that was nearest a point close by, starts
  /// the search, which then passes over every cell further off than it.
  Hit closest(const glm::vec3& p, Limb limb, uint32_t hint = kNoTriangle) const;

  size_t triangles() const { return m_triangles.size(); }

private:
  bool       accepts(uint32_t triangle, Limb limb) const;
  glm::ivec3 cellOf(const glm::vec3& p) const;

  std::span<const glm::vec3>  m_positions;
  std::span<const glm::uvec3> m_triangles;
  std::span<const Limb>       m_limbs;
  glm::vec3                   m_min  = glm::vec3(0.0f);
  float                       m_cell = 1.0f;
  glm::ivec3                  m_cells{1};
  std::vector<uint32_t>       m_start;  ///< cell c's triangles are m_filed[m_start[c]] up to m_start[c + 1]
  std::vector<uint32_t>       m_filed;
};

/// Each of `points` bound to the closest point of the surface its limb may bind to (`limbs` one a
/// point, or empty), beside each other on the background threads
std::vector<SurfacePoint> bindToSurface(const SurfaceIndex& surface, std::span<const glm::vec3> points, std::span<const Limb> limbs);

/// How far `deltas`, one a surface position, move a point bound to it
inline glm::vec3 moveOf(const SurfacePoint& point, std::span<const glm::vec3> deltas) {
  return point.weights.x * deltas[point.corners.x] + point.weights.y * deltas[point.corners.y]
         + point.weights.z * deltas[point.corners.z];
}

/// A geometry's rigidity groups (its `rigidity`): vertices that move as one block with their reference
/// vertices (an eye, the teeth, a hair's body), not as the surface under each of them does
struct Rigidity {
  struct Group {
    std::vector<uint32_t> references;  ///< the vertices whose average move the group takes
    std::vector<uint32_t> members;     ///< the vertices it moves
  };
  std::vector<Group> groups;
  std::vector<float> weights;  ///< each vertex's, 0 (with the surface) to 1 (with its group)
};

/// The rigidity groups of `geometry` (a geometry_library entry) of `vertexCount` vertices; none when
/// it has none
std::optional<Rigidity> readRigidity(Element geometry, size_t vertexCount);

/// `moves` (one a vertex) with each group's members moved toward the average of its references', by
/// their weights: an eyeball keeps its shape and goes where its socket does
void holdRigid(const Rigidity& rigidity, std::span<glm::vec3> moves);

}  // namespace fv::daz
