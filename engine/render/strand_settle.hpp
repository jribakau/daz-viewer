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

  bool empty() const { return strands.empty(); }
};

/// Perlin's bias then gain of `t` in [0, 1], as DAZ blends a strand's settings root to tip
[[nodiscard]] float settleBiasGain(float t, float bias, float gain);

/// The tables for `scene`'s settling strands.
/// @param positionOffset each vertex set's first vertex among the scene's positions, as the GPU packs them
/// @param normalOffset   and among its normals
[[nodiscard]] SettleTables settleTables(const scene::RenderScene& scene,
                                        std::span<const size_t>   positionOffset,
                                        std::span<const size_t>   normalOffset);

}  // namespace fv::render
