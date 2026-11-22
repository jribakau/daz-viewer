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
  std::vector<uint32_t> live;     ///< each set's live strands, each its place in `strands`, a set's after another's
  std::vector<Live>     setLive;  ///< one a settling set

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
/// (scene::sortByLod, as the DAZ import appends them), up to the first strand past the share. None for
/// a part whose first strand is past it, or whose triangles aren't a strand's whole.
[[nodiscard]] uint32_t liveTriangles(const scene::Strands& strands, std::span<const uint32_t> indices, float share);

/// The tables for `scene`'s settling strands.
/// @param positionOffset each vertex set's first vertex among the scene's positions, as the GPU packs them
/// @param normalOffset   and among its normals
[[nodiscard]] SettleTables settleTables(const scene::RenderScene& scene,
                                        std::span<const size_t>   positionOffset,
                                        std::span<const size_t>   normalOffset);

}  // namespace fv::render
