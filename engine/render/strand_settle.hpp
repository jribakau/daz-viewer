#pragma once

#include "engine/render/shaders/strand_settle.h"
#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace fv::render {

/// What the GPU settles a scene's settling strand hair from (RenderScene::settling) and draws its
/// ribbons again from (shaders/strand_settle.h), Vulkan-free so a test can step it on the CPU.
///
/// Each guide strand that settles is a chain; a hair grown about a guide runs through the guide's
/// points, so it isn't one, and moves as its guide settles. Its points are numbered chain by chain.
struct SettleTables {
  std::vector<shaderio::GpuSettleChain>    chains;
  std::vector<shaderio::GpuSettleDynamics> dynamics;
  std::vector<glm::vec4>                   position;  ///< as drawn; w 0 at a root (SettlePush::position)
  std::vector<glm::vec4>                   rest;      ///< as drawn; w its segment's shape share (SettlePush::rest)
  std::vector<uint32_t>                    cageOf;    ///< each point's place in `cage`
  std::vector<glm::vec4>                   cage;      ///< every settling set's cage, posed, one set after another
  std::vector<shaderio::GpuRibbonStrand>   strands;   ///< every strand of a settling set, guides and grown hairs
  std::vector<shaderio::GpuRibbonSet>      sets;
  std::vector<uint32_t>                    pointCage;  ///< each ribbon point's place in `cage`
  std::vector<float>                       halfWidth;
  std::vector<glm::vec2>                   shift;
  size_t                                   drawnVertices = 0;  ///< the ribbons' vertices, every set's
  /// A set's live hair: the strands drawn while it moves, of `live`, and the share of the set they are
  struct Live {
    uint32_t first = 0;
    uint32_t count = 0;
    float    share = 1.0f;
  };
  /// Each set's live strands, each its place in `strands`, a set's after another's: those at the head of
  /// its parts' triangles (liveTriangles), none for a set not in the order of their level of detail
  std::vector<uint32_t> live;
  std::vector<Live>     setLive;  ///< one a settling set
  /// Each of the scene's parts' triangles from its first that are those strands' (liveTriangles): none
  /// for a part of no settling set
  std::vector<uint32_t> partLive;

  bool empty() const { return strands.empty(); }
};

/// The triangles a strand set is drawn in at most while it moves (its live hair): its ribbons are drawn
/// again and its BLAS built anew every frame then, and both take as long as there are triangles. At
/// this many a build takes a few milliseconds; a hair of ten million is a share of a twentieth. More,
/// the hair moving looks nearer the hair at rest and its frames take longer.
inline constexpr size_t kLiveTriangles = 600'000;
/// The least share of a set's strands its live hair is: below it too few strands are left to show the
/// hair's shape, each drawn too wide (its width is the hair's over the share)
inline constexpr float kLeastLiveShare = 1.0f / 32.0f;

/// The share of `strands` drawn while they move, each as wide as the strands it stands for: those whose
/// scene::lodPlace is below it, kLiveTriangles of them at most
[[nodiscard]] float liveShare(const scene::Strands& strands);

/// How many of `indices`' triangles, from the first, are of `strands`' live hair at `share`: a part's
/// triangles strand after strand (Strands::appendTriangles) in the order of their level of detail
/// (scene::sortByLod, as the DAZ import appends them), its first strand whatever its place (so a small
/// group isn't left out), then up to the first strand past the share. None for a part whose triangles
/// don't start with a strand's whole.
/// @param walked where given, the strands of those triangles are appended to it, in their order
[[nodiscard]] uint32_t liveTriangles(const scene::Strands&     strands,
                                     std::span<const uint32_t> indices,
                                     float                     share,
                                     std::vector<uint32_t>*    walked = nullptr);

/// A settle's steps a frame, out of sight: about a millisecond of the GPU each for 7TEST's 17,000 guides,
/// so its 4 s take 15 frames of some 63 ms of it. More make those frames longer still; drawn as it fell,
/// its BLASes refitted each frame, 7TEST's frames took ten times the settle's own GPU time.
inline constexpr uint32_t kSettleStepsAFrame = 64;
/// A live settle's steps a frame at most (RenderSettings::liveHair): a fifteenth of a second's, so a frame
/// slower than that falls slower than it would rather than take longer still
inline constexpr uint32_t kLiveStepsAFrame = 16;

/// How many small steps (shaderio::kSettleStep) each frame of a settle takes, and whether it draws its
/// hair as it moves (its live hair), which is chosen as the settle starts and kept to its end: turned
/// off meanwhile, the TLAS would stand on the last frame's share of the hair until the last.
class SettlePace {
public:
  /// A frame of the settle begins, its first where `fresh`. A settle is drawn as it moves where it is
  /// `asked` to (RenderSettings::liveHair, of a hair GpuScene::settlesLive) and `watched` as it starts,
  /// whatever is asked after; once nobody watches (a picture of a size of its own, a still sequence), out
  /// of sight to its end, quickest.
  void frame(bool fresh, bool asked, bool watched);
  /// Out of sight to its end (its live hair can't be made)
  void hide() { m_live = false; }
  /// Whether it draws its hair as it moves
  bool live() const { return m_live; }
  /// The steps of the frame begun `gap` seconds after the last, `left` seconds of the settle to go, at
  /// least one and no more than are left. Out of sight, kSettleStepsAFrame; live, those of the time since
  /// the last frame, what is short of a whole step carried to the next (kLiveStepsAFrame at most, the
  /// time past them dropped). A frame quicker than a step takes one all the same.
  uint32_t steps(double gap, double left);

private:
  bool   m_live = false;
  double m_owed = 0.0;  // the live settle's seconds not yet stepped, short of a step
};

/// The tables for `scene`'s settling strands.
/// @param positionOffset each vertex set's first vertex among the scene's positions, as the GPU packs them
/// @param normalOffset   and among its normals
[[nodiscard]] SettleTables settleTables(const scene::RenderScene& scene,
                                        std::span<const size_t>   positionOffset,
                                        std::span<const size_t>   normalOffset);

}  // namespace fv::render
