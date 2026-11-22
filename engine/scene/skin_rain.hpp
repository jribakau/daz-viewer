#pragma once

#include "engine/scene/weather.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <stop_token>
#include <vector>

namespace fv::scene {

/// Water lying on a surface, in its own texture coordinates: a bead (a == b), or a stretch of the track a
/// run left from a to b, a ridge whose cross section is the bead's dome. Its outline is round on the skin
/// whatever the coordinates do there: `toTangent` (row-major) takes an offset in them to metres along
/// the surface's tangent (dP/du, across the normal) and bitangent (the normal crossed with it, turned to
/// dP/dv's side), as the path tracer makes them where a part has no tangents of its own.
struct WaterItem {
  std::array<float, 2> a{}, b{};
  std::array<float, 4> toTangent{};
  float                radius = 0.0f;  ///< metres: a bead's contact radius, a track's half width
  float                height = 0.0f;  ///< metres: its top over the skin

  bool operator==(const WaterItem&) const = default;
};

/// The water on one material's surface: its beads and tracks, and how damp it is all over, 0 to 1
struct WaterLayer {
  std::vector<WaterItem> items;
  float                  damp = 0.0f;

  bool operator==(const WaterLayer&) const = default;
};

/// The skin rain runs on: triangles of a mesh's vertices, each with its corners' texture coordinates and
/// its material (the group), and what lies across each of its edges
struct RainSurface {
  std::vector<uint32_t> tris;   ///< three a triangle
  std::vector<float>    uv;     ///< six a triangle
  std::vector<int32_t>  group;  ///< a triangle's material; -1: drawn by none
  std::vector<int32_t> across;  ///< three a triangle: across edge k (corner k to k + 1), 3 * triangle + its edge; -1: none

  size_t triangles() const { return group.size(); }
};

/// A surface from its parts, `across` made from the triangles' shared edges (an edge a third triangle
/// shares has none across)
RainSurface rainSurface(std::vector<uint32_t> tris, std::vector<float> uv, std::vector<int32_t> group);

/// What a rain pass runs on beside the surface: its vertices where they stand, metres, and which way is
/// down in their space
struct RainInput {
  std::span<const glm::vec3> posed;
  glm::dvec3                 down{0.0, -1.0, 0.0};
};

/// A bead at a point of a triangle whose corners 1 and 2 weigh b1 and b2 (corner 0 the rest)
struct RainBead {
  uint32_t tri = 0;
  float    b1 = 0.0f, b2 = 0.0f;
  float    radius = 0.0f;  ///< metres, where it meets the skin
  float    height = 0.0f;  ///< metres
};
/// A stretch of a run's track inside one triangle, from (a1, a2) to (b1, b2)
struct RainTrack {
  uint32_t tri = 0;
  float    a1 = 0.0f, a2 = 0.0f, b1 = 0.0f, b2 = 0.0f;
  float    radius = 0.0f;  ///< metres, half its width
  float    height = 0.0f;  ///< metres
};
/// What a pass left on the skin
struct RainResult {
  std::vector<RainBead>  beads;
  std::vector<RainTrack> tracks;
  float                  damp    = 0.0f;  ///< how wet the skin is all over, 0 to 1
  int                    landed  = 0;     ///< drops that reached the skin
  int                    runs    = 0;     ///< times a bead started to run
  int                    dripped = 0;     ///< beads that fell off
};

/// Rain on a figure's skin, as a pure function (the old renderer's rain_sim, after DripSim, a Skyrim mod):
/// drops land where the rain reaches the body, slanted by gusts from any side, and merge into beads; a bead
/// too heavy for its slope runs down the skin the way gravity pulls it, wandering a little by a noise over
/// the body and along a crease, leaving a film and now and then a small bead behind, swallowing the beads
/// it meets; what hangs under a chin or a fingertip drips off once heavy enough; once the rain stops, it
/// dries. A sketch of what sessile drops do, its numbers the old renderer's, set by eye. Seeded: the same
/// surface, pose, settings and seed give the same water. Nothing for rain that is off, nor once `stop` is
/// asked (it looks between its steps).
RainResult simulateRain(const RainSurface& surface, const RainInput& in, const SkinRain& settings, std::stop_token stop = {});

/// What the path tracer draws of a pass: each material's water (its beads and tracks in its texture
/// coordinates, and the damp), by material; every material of the surface is damp, beads or none
std::map<int32_t, WaterLayer> waterLayers(const RainSurface& surface, const RainInput& in, const RainResult& result);

/// The 2x2 (row-major) taking an offset in a triangle's texture coordinates to metres along its tangent
/// and bitangent (WaterItem::toTangent); false for a triangle without area in either. `p` in metres.
bool uvToTangent(const std::array<glm::dvec3, 3>& p, const std::array<std::array<float, 2>, 3>& uv, std::array<float, 4>& out);

/// The water tables the path tracer reads (shaders/water.h.slang): a grid for each of the scene's
/// materials over the coordinates its domes reach, each cell listing the domes that reach into it, so a
/// hit looks at a few domes, not all of them (the old renderer's scene_water)
struct WaterTables {
  /// Grid::flags: the material is a figure's skin or nails, which its rain's water lies on
  static constexpr uint32_t kTakes = 1u;
  /// Grid::flags: the rain in the air doesn't soak it (skin, an eye, what light goes into)
  static constexpr uint32_t kKeepsDry = 2u;
  /// A material's grid: where it starts in texture coordinates, its cells a unit, its size and its first
  /// cell; width 0 for one without domes. `damp` how wet it is all over; `flags` what it takes of the rain.
  struct Grid {
    glm::vec2 uvMin{0.0f};
    glm::vec2 cellsPerUv{0.0f};
    uint32_t  width     = 0;
    uint32_t  height    = 0;
    uint32_t  firstCell = 0;
    float     damp      = 0.0f;
    uint32_t  flags     = 0;
  };
  std::vector<Grid>       grids;  ///< one a material
  std::vector<glm::uvec2> cells;  ///< each a run of `refs`: its first and its count
  std::vector<uint32_t>   refs;   ///< into `items`
  std::vector<WaterItem>  items;

  bool empty() const { return grids.empty(); }
};

/// How far a dome wets the skin past its outline, as a share of its radius (the old renderer's kWaterHalo)
inline constexpr float kWaterHalo = 1.5f;
/// A cell's size on the skin, metres: about a bead across, so a hit looks at a handful
inline constexpr float kWaterCell = 5e-3f;
/// At most this many cells a side
inline constexpr uint32_t kWaterCellsMost = 512;

/// `materials` grids, each layer in its material's (a material past `materials` is left out)
WaterTables packWater(uint32_t materials, std::span<const std::pair<uint32_t, const WaterLayer*>> layers);

}  // namespace fv::scene
