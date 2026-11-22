#pragma once

#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace fv::scene {

/// A strand that runs this straight out from the roots' middle at a point (the sine between the two,
/// near enough) has no ribbon across there: it keeps the last point's, or takes any. The settle's
/// shader draws ribbons again with the same (render/shaders/strand_settle.h).
inline constexpr float kRibbonLeastAcross = 1e-6f;
/// How far from +Y a strand's direction must stand for +Y to give a ribbon across it (cos 25 degrees)
inline constexpr float kRibbonNotUpright = 0.9f;

/// Strand hair: polylines through a vertex set's positions (its cage, as a subdivision's: what a skin
/// poses and a morph shapes), each drawn as a flat ribbon (expandStrands) once posed. A ribbon lies
/// across its strand and across the direction out from the roots' middle, so it lies flat on the
/// hair's volume and faces outward as a card would (the old renderer's strandRibbons); its width is
/// its point's, which grows in from nothing at the root.
///
/// Its drawn vertices: point c's two edges are 2c and 2c + 1; with two pieces a segment, segment k's
/// middle (on its chord) is drawn after the points, as 2 (points + k) and 2 (points + k) + 1. A
/// strand of n points has n - 1 segments, the k-th of strand i being start[i] - i + its own.
struct Strands {
  /// The most pieces a segment is drawn in: two halve how far a long thin segment's box reaches into
  /// its neighbours' for the ray tracer (the old renderer measured a still 15% faster than with one)
  static constexpr uint32_t kMostPieces = 2;
  /// dynamicsOf's value for a strand that stays as it is
  static constexpr uint32_t kStill = ~0u;

  /// How a strand settles under gravity (the renderer's strand settle, render/strand_settle.h): its
  /// surface's dForce simulation settings, as DAZ Studio's names have them
  struct Dynamics {
    float shapeRoot = 0.9f;    ///< Local Shape Constraint Stiffness: how firmly it keeps its shape, 0 to 1, at the root
    float shapeTip  = 0.5f;    ///< Local Shape Constraint Tip Stiffness: and at the tip
    float shapeBias = 0.0f;    ///< Local Shape Constraint Stiffness Bias: root to tip, Perlin's bias
    float shapeGain = 0.5f;    ///< Local Shape Constraint Stiffness Gain: and gain
    float bend      = 0.5f;    ///< Bend Stiffness, 0 to 1: how it holds its curve against its weight
    float damping   = 0.08f;   ///< Damping: the share of its speed lost a sixtieth of a second
    float friction  = 0.4f;    ///< Friction: the share of its speed along a surface lost on touching it
    float offset    = 0.002f;  ///< Collision Offset: how far off a surface it rests, metres
    float strength  = 1.0f;    ///< Dynamics Strength: how far it goes toward where it settles, 0 to 1
    bool  collides  = true;    ///< Collide: it rests on what it falls onto, or passes through

    bool operator==(const Dynamics&) const = default;
  };

  std::vector<uint32_t> start;      ///< strand i is points[start[i]] up to start[i + 1], root first, two or more
  std::vector<uint32_t> points;     ///< into the cage
  std::vector<float>    halfWidth;  ///< each point's: half the ribbon's width there, scene units
  std::vector<float>    along;      ///< each point's place along its strand, 0 at the root, 1 at the tip
  /// Each point's place off the line its points draw, scene units: across the strand (where its
  /// ribbon lies) and out from the roots' middle, as posed. A hair grown about a guide runs through
  /// the guide's points, kept this far off them. Empty: every strand on its points.
  std::vector<glm::vec2> shift;
  uint32_t               pieces = kMostPieces;  ///< each segment is drawn in this many, 1 or 2
  /// What its strands settle by (dForce hair's); none: it stays as it is drawn
  std::vector<Dynamics> dynamics;
  /// Each strand's, into `dynamics`, or kStill; empty with it. A hair grown about a guide runs through
  /// the guide's points, so it moves as the guide settles, whatever its own.
  std::vector<uint32_t> dynamicsOf;
  /// Its parts' triangles are appended strand by strand in the order of their level of detail
  /// (sortByLod, as the DAZ import appends them), so any share of them is the head of each part's: the
  /// renderer draws its hair as it moves only then (render::liveTriangles)
  bool lodOrdered = false;

  size_t strandCount() const { return start.empty() ? 0 : start.size() - 1; }
  /// Whether any of its strands settles
  bool settles() const {
    return std::ranges::any_of(dynamicsOf, [](uint32_t d) { return d != kStill; });
  }
  size_t segmentCount() const { return points.size() - strandCount(); }
  /// The vertices expandStrands draws
  size_t drawnCount() const { return 2 * (points.size() + (pieces > 1 ? segmentCount() : 0)); }
  /// Appends strand `i`'s triangles on the drawn vertices, two a piece
  void appendTriangles(size_t i, std::vector<uint32_t>& indices) const;
  /// What makes it unfit to draw over a cage of `cageCount` (a strand of under two points, a point
  /// past the cage, a width, a place along it or a shift missing, a strand's dynamics that aren't
  /// there), or empty when it is fine
  [[nodiscard]] std::string firstProblem(size_t cageCount) const;
};

/// Perlin's bias then gain of `t` in [0, 1], as DAZ blends a hair's settings and colours root to tip
/// (Root To Tip Bias and Gain, a dForce hair's stiffness bias and gain; the old renderer's biasOf and
/// gainOf): 0.5 for either leaves `t` as it is
[[nodiscard]] float biasGain(float t, float bias, float gain);

/// Where strand `strand` of a hair comes in its level of detail, 0 up to 1: a share of a hair's strands
/// drawn for them all (the renderer's live hair, render/strand_settle.hpp) is those whose place is
/// below the share, so any share is spread evenly over the hair, and a larger one holds every smaller
/// one's strands. A hash of its number: the same for a strand wherever it is asked.
[[nodiscard]] float lodPlace(size_t strand);

/// `strands` (strand numbers of one hair) in the order of their level of detail, lowest place first,
/// those of a place by their number: triangles appended in it have any share's at their head
void sortByLod(std::vector<size_t>& strands);

/// The middle of `strands`' roots on the posed `cage`, which their ribbons face away from
[[nodiscard]] glm::vec3 rootsMiddle(const Strands& strands, std::span<const glm::vec3> cage);

/// The ribbons of `strands` over the posed `cage`: their positions, normals (across the ribbon,
/// outward) and texture coordinates (u across, 0 on one edge and 1 on the other; v along, 0 at the
/// root and 1 at the tip)
[[nodiscard]] Vertices expandStrands(const Strands& strands, std::span<const glm::vec3> cage);

}  // namespace fv::scene
