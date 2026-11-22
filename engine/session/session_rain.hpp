#pragma once

#include "engine/doc/document.hpp"
#include "engine/scene/flat_prop.hpp"
#include "engine/scene/skin_rain.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <vector>

/// What the session makes of the rain on its figures' skin (session_rain.cpp)
namespace fv::session::detail {

/// A figure's materials' water, by its model's material
using SkinLayers = std::map<int32_t, scene::WaterLayer>;

/// What a surface takes of the rain (scene::WaterTables' flags): a figure's skin and nails its rain's water;
/// the rain in the air soaks into none of what scatters light under it or lets it in (skin, an eye, a mouth)
uint32_t waterFlagsOf(const scene::SurfaceFacts& facts);

/// What a figure's rain runs on, from its flatten (scene::FlatProp::scene, in its model's own space): the
/// triangles of the vertex sets that hold its skin (a part of a material `flags` says takes water, one a
/// material), each corner's texture coordinates and its material, and those sets' vertices where their
/// placements stand them in the model, one set after another. A set without texture coordinates is left out.
struct RainBody {
  scene::RainSurface     surface;
  std::vector<glm::vec3> positions;
};
RainBody rainBodyOf(const scene::RenderScene& flat, std::span<const uint8_t> inWorld, std::span<const uint32_t> flags);

/// The water tables a draw puts with its scene (RenderScene::water): each prop's materials' flags (`flags`,
/// by prop, one a material of its model) and its figure's water (`layers`, by prop), each in its materials,
/// which start at `bases` among the scene's (DrawCache::materialBases); none where no material takes any
std::shared_ptr<const scene::WaterTables> sceneWater(uint32_t                                         materials,
                                                     const std::map<uint32_t, uint32_t>&              bases,
                                                     const std::map<uint32_t, std::vector<uint32_t>>& flags,
                                                     const std::map<uint32_t, std::shared_ptr<const SkinLayers>>& layers);

}  // namespace fv::session::detail
