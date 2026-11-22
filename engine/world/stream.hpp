#pragma once

#include "engine/scene/scene.hpp"
#include "engine/world/world.hpp"

#include <glm/glm.hpp>

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <vector>

namespace fv::world {

/// What else a quad holds beside its ground and water, made with them by whoever plants or builds on the
/// planet (the session's plants: what stands on it, its roads), any thread; shared by the cuts that hold it
struct ChunkExtra {
  virtual ~ChunkExtra() = default;
  /// The GPU memory it takes as uploaded, bytes, about: none where it shares what it draws
  virtual uint64_t bytes() const { return 0; }
};

/// How a planet's quads are made beyond its ground: a lift of their ground (a far wood's canopy:
/// groundMesh's), and what else each holds (ChunkExtra), made from its ground mesh before it is drawn. Both
/// may be empty; any thread.
struct ChunkPlan {
  std::function<LiftOf(const World&, const Quad&)>                                              lift;
  std::function<std::shared_ptr<const ChunkExtra>(const World&, const Quad&, const ChunkMesh&)> extra;
};

/// A quad's ground and its inland water as the renderer draws them: each a vertex set (its positions
/// about its centre, its normals, its colours) and its triangles, made once and shared by every scene
/// that draws the quad, so the GPU keeps what a draw shares with the last (render::GpuScene's sharing by
/// object)
struct Chunk {
  /// One mesh of it
  struct Mesh {
    std::shared_ptr<const scene::Vertices> vertices;
    scene::SharedVector<uint32_t>          indices;
    glm::dvec3                             centre{0.0};  ///< where its vertices are about, in the planet's scene frame
  };
  Quad   quad;
  Mesh   ground;
  Mesh   water;          ///< its lakes' and rivers' surfaces; no vertices where it has none
  double lowest  = 0.0;  ///< its ground's elevations: under 0, the sea lies on it
  double highest = 0.0;
  /// What else it holds (ChunkPlan::extra); none for none
  std::shared_ptr<const ChunkExtra> extra;
  /// The GPU memory its meshes take as uploaded, bytes, about: their vertices and triangles
  uint64_t bytes() const;
};

/// A quad's chunk (groundMesh, waterMesh), as `plan` makes it beyond its ground: a few milliseconds of
/// noise, any thread
Chunk makeChunk(const World& world, const Quad& quad, const ChunkPlan& plan = {});

/// Which of a planet's quads draw as an eye moves, followed a step at a time (the old renderer's
/// fv_host_world.cpp followPlanet, landPlanet, resolvePlanet): what is shown is always a whole cut of the
/// quadtrees, the sphere once over, so there is never a hole to see the sky through.
///
/// - A shown quad the selection has split gives way to its four children once all four are made.
/// - Shown quads under one the selection has whole give way to it once it is made.
///
/// The first cut is made whole before any of it shows. Single-threaded: its owner's (the session's
/// world worker), the chunks it holds shared with whoever draws them.
class Stream {
public:
  /// How many quads a batch of wanted() is at most: whole families (four children together), the nearest
  /// along the eye's way first, so a batch is back soon and what the eye has come to since is asked for
  /// without waiting for the rest (the old renderer's three flights of eight)
  static constexpr size_t kBatch = 24;
  /// How fast the eye's speed follows its steps, seconds; and a step longer than this many of its heights
  /// over the ground (or metres, near it), or after a pause this long, is a jump, no speed
  static constexpr double kEyeSpeedOver  = 0.15;
  static constexpr double kEyeJump       = 0.2;
  static constexpr double kEyeJumpLeast  = 40.0;
  static constexpr double kEyePauseLeast = 0.5;
  /// An eye that stands still slower than this, metres a second, stands: its speed is none
  static constexpr double kEyeStill = 0.05;
  /// The cut is selected again once the eye, or where it will be, has gone this share of its height over
  /// the ground, at least kReselectLeast metres, or kReselectSeconds of its way at speed
  static constexpr double kReselectShare   = 0.05;
  static constexpr double kReselectLeast   = 0.5;
  static constexpr double kReselectSeconds = 0.1;

  explicit Stream(std::shared_ptr<const World> world);

  const World& world() const { return *m_world; }
  /// The same, shared: what a cut drawn of it keeps of it
  const std::shared_ptr<const World>& planet() const { return m_world; }

  /// The eye is at `eye` (the planet's scene frame) at `seconds` (any steady clock's): its speed follows,
  /// and the cut is selected again when it (or where it is going) has moved far enough. Followed again
  /// where it stands, its speed dies down as it did a frame at a time (the old renderer's followPlanet ran
  /// every frame), so the cut it leads to comes back to the eye, as fine as it stands: see moving().
  /// @return whether it was selected again
  bool follow(const glm::dvec3& eye, double seconds);
  /// Whether the eye has a speed still, which the selection leads by and keeps its quads as wide as: until it
  /// is none, an eye that stopped is to be followed again where it stands
  bool moving() const { return m_velocity != glm::dvec3(0.0); }
  /// What to make next, marked as being made: the first cut whole (every leaf not made); then up to
  /// kBatch, by family, the children of shown quads the selection has split and the quads it has whole
  /// over shown ones, the family nearest the eye or where it is going first. None once nothing is wanted.
  std::vector<Quad> wanted();
  /// What was made (of wanted()'s): kept while still waited for, and the cut resolved with it
  /// @return whether the cut shown changed
  bool land(std::vector<Chunk> made);
  /// The cut shown, by quad: empty until the first is whole
  const std::map<Quad, Chunk>& shown() const { return m_shown; }
  /// The quads the eye's cut asks for
  const Selection& selection() const { return m_selection; }
  /// How many quads the cut asks for that aren't shown yet
  size_t waiting() const;

private:
  /// The cut resolved: what has come in takes the place of what it is made to replace, as a whole family
  /// @return whether the cut shown changed
  bool resolve();

  std::shared_ptr<const World> m_world;
  Selection                    m_selection;
  bool                         m_selected = false;
  glm::dvec3                   m_selectedFor{0.0}, m_selectedAhead{0.0};
  double                       m_eyeHeight = 0.0;
  glm::dvec3                   m_eyeWas{0.0};
  double                       m_eyeWasAt = 0.0;
  bool                         m_eyeKnown = false;
  glm::dvec3                   m_velocity{0.0};
  std::map<Quad, Chunk>        m_shown;
  std::map<Quad, Chunk>        m_arrived;
  std::vector<Quad>            m_making;  // asked for and not landed
};

}  // namespace fv::world
