#pragma once

#include "engine/daz/mesh.hpp"
#include "engine/doc/document.hpp"
#include "engine/scene/model.hpp"
#include "engine/scene/skin_rain.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <vector>

namespace fv::daz {
class EditableFigure;
}

/// What the session makes of the rain on its figures' skin (session_rain.cpp)
namespace fv::session::detail {

/// A figure's materials' water, by its model's material
using SkinLayers = std::map<int32_t, scene::WaterLayer>;

/// What a surface takes of the rain (scene::WaterTables' flags): a figure's skin and nails its rain's water;
/// the rain in the air soaks into none of what scatters light under it or lets it in (skin, an eye, a mouth)
uint32_t waterFlagsOf(const scene::SurfaceFacts& facts);

/// The polygons a SubD vertex set of a figure's model is the cage of (daz::EditableFigure's OwnMesh or
/// WornMesh): its rain runs on them, as the old renderer's ran on its cage, not on what the cage refines to
struct RainCage {
  uint32_t                                set = 0;  ///< the model's vertex set
  std::shared_ptr<const daz::PolygonMesh> mesh;     ///< at rest: its corners, one a cage vertex
  std::shared_ptr<const daz::UvSet>       uvs;      ///< its corners' texture coordinates
  size_t groups = 0;  ///< its material groups: those with polygons each a part on the set, in their order

  bool operator==(const RainCage&) const = default;  ///< the same set of the same polygons and UVs
};
/// The cages of `figure`'s SubD sets in `model` (its own meshes', then what it wears'); none for a figure
/// drawn at its cage
std::vector<RainCage> rainCagesOf(const daz::EditableFigure& figure, const scene::Model& model);

/// What a figure's rain runs on, of its model as it is made (its pose apart): the triangles of the vertex
/// sets that hold its skin (a part of a material `flags` says takes water, but a set hidden), each corner's
/// texture coordinates and its material, and where each of its vertices comes from. A set's vertices are
/// welded where a UV seam split them, so the water runs on over a seam and from one material onto the next
/// (the old renderer's rainSurface over its cage): a SubD set is its cage's polygons, fanned from their first
/// corner in their order; another its parts' triangles, in theirs, each vertex the first at its position.
/// A set without texture coordinates, of strands, or a SubD set without its cage is left out.
struct RainSkin {
  scene::RainSurface    surface;
  std::vector<uint32_t> set;     ///< each vertex of the surface: the model's vertex set it is of
  std::vector<uint32_t> vertex;  ///< and its vertex there
};
RainSkin rainSkinOf(const scene::Model& model, std::span<const RainCage> cages, std::span<const uint32_t> hidden, std::span<const uint32_t> flags);

/// `skin`'s vertices where `pose` stands `model`, in its own space (each skinned set posed by its joints, the
/// rest placed at its first part's node), metres
std::vector<glm::vec3> rainPositions(const RainSkin& skin, const scene::Model& model, const scene::NodePose& pose);

/// The water tables a draw puts with its scene (RenderScene::water): each prop's materials' flags (`flags`,
/// by prop, one a material of its model) and its figure's water (`layers`, by prop), each in its materials,
/// which start at `bases` among the scene's (DrawCache::materialBases); none where no material takes any
std::shared_ptr<const scene::WaterTables> sceneWater(uint32_t                                         materials,
                                                     const std::map<uint32_t, uint32_t>&              bases,
                                                     const std::map<uint32_t, std::vector<uint32_t>>& flags,
                                                     const std::map<uint32_t, std::shared_ptr<const SkinLayers>>& layers);

}  // namespace fv::session::detail
