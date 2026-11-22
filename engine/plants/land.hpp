#pragma once

//-------------------------------------------------------------------------------------------------------
// Planted land round the scene (the backdrop's meadow and forest; the old renderer's fv_backdrop.hpp):
// ground that rolls away from where the figures stand, planted with the kit's plants.
//
// - A meadow: grass and flowers underfoot, saplings, bushes and a few rocks further out, trees in
//   groves that close into a wood round it, and wooded hills beyond.
// - A forest: a glade a few metres across in a fir wood that runs to the horizon, with ferns in
//   drifts, sparse grass, bushes, mossy rocks, stumps and dead wood on a floor of needles.
//
// Everything here follows from the land's numbers alone (Land, a backdrop's), so a scene file keeps only
// those: the ground's height (`height`), its mesh (`terrain`), and where each plant stands, by a seed.
// But for what stands in the scene (`Standing`): the ground is level as far as the props reach (the
// land's `clearing`), no tree, bush or rock stands where something of a prop is over it, and no tile of
// grass lies where a floor does. Two ways of standing:
//
// - Trees, saplings, bushes, rocks and dead wood each have a place (`layers`, `scatter`): a variant of
//   the kit's model is drawn once with its places as instances. They stand where the seed puts them, the
//   trees out to the horizon.
// - Grass, and what stands in drifts in it (a meadow's flowers, a forest's ferns), are tiles
//   (`grassCovers`, `drifts`, `patch`, `grassTiles`, `driftTiles`): a square of ground with its few
//   hundred plants is one mesh, made once, and drawn wherever a square of its kind lies. Which squares
//   are thick, thinner or sparse follows where one looks from, so there is grass under any camera, and a
//   camera's move changes a few tiles at the level boundaries, far from it, and nothing near.
//
// Vulkan-free; distances in metres, the figures' floor at y = 0.
//-------------------------------------------------------------------------------------------------------

#include "engine/scene/backdrop.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <compare>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fv::plants {

/// What a backdrop's land is planted by: the backdrop's own numbers, and how far round the figures what
/// stands in the scene keeps the ground level (the old renderer's Spec)
struct Land {
  scene::Backdrop::Kind kind     = scene::Backdrop::Kind::None;
  int                   seed     = 1;
  double                size     = 60.0;   ///< metres across the thick grass round where one looks from
  double                density  = 1.0;    ///< of every layer's own
  double                relief   = 1.0;    ///< how hilly the ground is beyond the clearing, 0 flat to 2
  bool                  mature   = false;  ///< grown firs among the near woods' young ones
  double                clearing = 5.0;    ///< how far from the origin the ground is level (levelFor)
  bool                  operator==(const Land&) const = default;
};
/// The land `backdrop` plants, level `clearing` metres round the figures
Land landOf(const scene::Backdrop& backdrop, double clearing);
/// Whether it is planted at all: a meadow or a forest
bool planted(const Land& land);

/// The ground stays flat (the floor's height) within this of the origin, where the figures stand (the
/// land's `clearing`: further with props further out), and rises into its hills over kClearingEdge more,
/// or half the clearing when that is more
inline constexpr float kClearing     = 5.0F;
inline constexpr float kClearingEdge = 25.0F;
/// Where the land's hills have risen: the horizon of a camera on the ground
inline constexpr float kHorizon = 900.0F;
/// Where the trees have thinned out to nothing: beyond, woods are a colour of the ground (`woods`)
inline constexpr float kTreesEnd = 2200.0F;
/// Where the ground ends: ridges some hundreds of metres high by then, kilometres off, so a camera in the
/// air has land to the haze and not a disc's edge
inline constexpr float kLandsEnd = 8000.0F;
/// The ground's mesh: each ring this much further out than the last. Fine enough that the creases between
/// its triangles stay under the grass's blades (at twice this, the grass from straight above showed arcs
/// along the rings)
inline constexpr float kMeshGrowth = 0.03F;
/// How fast the far ground's colour patches grow with their distance, as a share of it: a colour that
/// changes over less than a few rings is drawn as blocks (`woods`, the drier drifts, Layer::patchGrows)
inline constexpr float kPatchGrowth = 0.18F;
/// Where a meadow's groves have closed into the wood round it
inline constexpr float kWoods = 260.0F;

/// The ground's height over the floor at (x, z)
float height(const Land& land, float x, float z);

// ---- what stands in the scene ----------------------------------------------------------------------
//
// The props' triangles on the plan of the ground, as a grid of cells: what the land keeps clear of. A fir
// is not to stand in a house, nor grass to come up through its floor; a fence or a ruin's walls take only
// the ground they are over, so a yard inside a fence keeps its grass and its trees. Heights are over the
// floor. Two things are kept of a cell: whether anything is over it at all, up to kOverhead (what has a
// place keeps clear of that: `over`, `clearOf`), and whether its middle is covered low down, under
// kGrassBar (a floor, a slab, a car: grass keeps clear of that, a tile at a time: `covered`, `tileTaken`).
inline constexpr float kOverhead = 25.0F;
inline constexpr float kGrassBar = 1.5F;
/// A tile of grass is left out when this share of it is covered: a tile is one mesh, so a tile half under
/// a wall either reaches in under the floor or leaves bare ground outside it. A tile of what stands in
/// drifts in the grass (flowers, ferns) at less: its grid is coarser, and flowers on a road are seen.
inline constexpr float kTileTaken  = 0.6F;
inline constexpr float kDriftTaken = 0.25F;
/// What has a place stands clear by this share of its own half width, a fir's lowest branches' reach
inline constexpr float kCrownShare = 0.7F;
/// A cell of the grid, metres, and the most cells a side (past that many the cells grow)
inline constexpr float kStandingCell      = 0.5F;
inline constexpr int   kStandingMostCells = 4096;

class Standing {
public:
  Standing() = default;
  /// A grid over the plan between two corners (x, z), its cells kStandingCell across, or larger over more
  /// than a couple of kilometres
  Standing(glm::vec2 lo, glm::vec2 hi);
  /// A triangle of a prop, where it is in the scene, its heights over the floor
  void add(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c);
  bool empty() const { return m_reach <= 0.0F; }
  /// Whether anything is over the ground within `radius` of a place
  bool over(float x, float z, float radius) const;
  /// The share of a square of the ground that is covered low down
  float covered(float x0, float z0, float x1, float z1) const;
  /// How far from the origin the furthest thing over the ground is
  float reach() const { return m_reach; }
  bool  operator==(const Standing&) const = default;

private:
  void    mark(int x, int z, uint8_t what);
  uint8_t at(int x, int z) const {
    return x < 0 || z < 0 || x >= m_nx || z >= m_nz ? uint8_t(0) : m_cells[size_t(z) * size_t(m_nx) + size_t(x)];
  }
  glm::vec2            m_lo{0.0F};
  float                m_cell = kStandingCell;
  int                  m_nx = 0, m_nz = 0;
  float                m_reach = 0.0F;
  std::vector<uint8_t> m_cells;  // bit 0: something over it; bit 1: its middle covered low down
};

/// The land's `clearing` for what stands: the ground level out to a few metres past the furthest of it,
/// in steps of ten metres, so a prop dragged about makes the ground again only now and then
double levelFor(const Standing& standing);
/// The places of `placed` that stand clear: none with anything over the ground within `radius` times its
/// size (a place's scale: `scatter`) of its foot
std::vector<glm::mat4> clearOf(const Standing& standing, std::vector<glm::mat4> placed, float radius);
/// Whether a tile `size` metres across, at cell (x, z) of its grid, is left out: `share` of it covered
bool tileTaken(const Standing& standing, float size, int32_t x, int32_t z, float share = kTileTaken);

/// The ground's height at (x, z) as its mesh draws it (`terrain`): the height at the mesh's vertices,
/// flat across each triangle between. What stands on the ground stands on this: the mesh's triangles are
/// metres across a few tens of metres out and tens of metres across a few hundred out, and the height's
/// bumps bulge through them, so grass laid on `height` was buried on the triangles' ridges and floated
/// over their hollows.
float groundAt(const Land& land, float x, float z);

/// How much of a place is wood that no tree stands for, 0 to 1: beyond where the far trees keep their
/// cover, where their layer's groves are. The ground is that much the colour of a wood seen from afar, so
/// the few trees that still stand out there read as the edge of one.
float woods(const Land& land, float x, float z);

/// The ground as a mesh: a disc, its rings fine underfoot and coarser with distance out to kLandsEnd, with
/// smooth normals and texture coordinates that tile every `tile` metres
struct Terrain {
  std::vector<glm::vec3> positions;
  std::vector<glm::vec3> normals;
  std::vector<glm::vec2> uvs;
  /// 0..1 a vertex, in drifts some 40 m across: where the ground is drier (the kit's two tints mixed)
  std::vector<float>    shades;
  std::vector<float>    woods;  ///< `woods` a vertex
  std::vector<uint32_t> indices;
};
Terrain terrain(const Land& land, float tile);

/// A layer of one role's plants
struct Layer {
  std::string role;                    ///< the kit's role it plants: sapling, tree, grown, shrub, rock, stump, log
  double      perSquareMetre = 1.0;    ///< where it stands thickest, before the land's density
  float       from           = 0.0F;   ///< none nearer the origin than this
  float       to             = 30.0F;  ///< nor further
  /// Past `thin` metres the layer thins as 1 / (1 + (d / thin)^2) and each plant grows by the root of
  /// that, up to `grow` times, so distant ground keeps its cover with far fewer plants. 0: even.
  /// `thinFrom`: the distance that counts from.
  float thin     = 0.0F;
  float grow     = 1.0F;
  float thinFrom = 0.0F;
  float fade     = 0.0F;  ///< metres before `to` over which it thins out to nothing, so it has no edge
  /// In drifts and groves: the share of the ground it stands on at all (1 everywhere), by a noise `patch`
  /// metres across; and how much nearer its far edge it fills in whatever the noise (0 none), or nearer
  /// its near edge, so a layer that carries a closed one on opens out of it
  float cover     = 1.0F;
  float patch     = 20.0F;
  float closeFar  = 0.0F;
  float closeNear = 0.0F;
  float closeSpan = 0.0F;  ///< metres from the near edge over which closeNear opens; 0: three tenths of the layer
  /// Past where it is `patch` already, the groves are this share of the distance across
  float patchGrows = 0.0F;
  float scaleMin   = 0.8F;
  float scaleMax   = 1.25F;
  float sink       = 0.0F;  ///< metres into the ground, times its scale: a trunk's foot on a slope
};
std::vector<Layer> layers(const Land& land);

// ---- grass and its drifts: tiles

/// One kind of tile: a square `tile` metres across with `perSquareMetre` of its role's plants
struct Cover {
  std::string role;  ///< grass | flower | fern
  float       tile           = 2.0F;
  double      perSquareMetre = 1.0;  ///< the land's density already in it
  float       scaleMin       = 0.8F;
  float       scaleMax       = 1.25F;
  float       sink           = 0.0F;  ///< metres into the ground: a flat tile on rolling ground would show its edge
  /// The share of the tile its plants stand on, in clumps a little under half the tile across, as thick
  /// in them as keeps the tile's count: 1 evenly over it
  float    clumps = 1.0F;
  uint32_t salt   = 0;  ///< which arrangement: two covers alike but for this are two patches
  /// What its plants' colour is multiplied by, the light they reflect and the light they pass on alike
  glm::vec3 tint{1.0F};
  bool      operator==(const Cover&) const = default;
};

/// The grass's three levels, the finest first: thick grass underfoot in 2 m tiles, thinner and larger in
/// 4 m tiles, sparse tufts in 8 m tiles; each tile of one level is four of the next finer
inline constexpr size_t         kGrassLevels = 3;
std::array<Cover, kGrassLevels> grassCovers(const Land& land);
/// How far from where one looks each level reaches: the last, where the grass ends
std::array<float, kGrassLevels> grassReach(const Land& land);
/// What stands in drifts in the grass, a meadow's flowers and a forest's ferns: two tiles, a drift's middle
/// and its edge, on the grass's middle grid
struct Drifts {
  std::array<Cover, 2> covers;         ///< the middle's, the edge's
  float                reach  = 0.0F;  ///< how far from where one looks they are laid
  float                across = 9.0F;  ///< metres across a drift, about
  float                middle = 0.2F;  ///< the share of the ground that is a drift's middle
  float                ground = 0.4F;  ///< and that is drift at all
};
Drifts drifts(const Land& land);

/// The plants of one tile of `cover`, about its centre on y = 0: per variant of the role, each plant's
/// matrix in the tile
std::vector<std::vector<glm::mat4>> patch(int seed, const Cover& cover, uint32_t variants);

/// A tile's cell on the grid of its level's size: it covers [x, x + 1) x [z, z + 1) tiles of it
struct Tile {
  int32_t x                              = 0;
  int32_t z                              = 0;
  uint8_t level                          = 0;
  auto    operator<=>(const Tile&) const = default;
};

/// Where one looks from: (x, how high over the ground, z). A level's reach is a distance from that point,
/// so a camera up in the air has the thick grass under it only once it is near enough to see its blades.
using Focus = glm::vec3;
/// The grass's tiles for where one looks from (`foci`; none: the origin): every coarse cell within reach
/// of a focus is one sparse tile, or, nearer, its four cells of the middle level, each of those one tile or
/// its four thick ones. No ground is covered twice or left out. `was`, the tiles as last asked for: a cell
/// that was split stays split until a little further than where it splits (kStaysSplit). `standing`: a
/// cell that something of the scene covers a part of is split however far it is, down to the thick tiles.
inline constexpr float kStaysSplit = 1.12F;
std::vector<Tile> grassTiles(const Land& land, std::span<const Focus> foci, std::span<const Tile> was = {}, const Standing* standing = nullptr);
/// The drifts' tiles: `level` 0 a drift's middle, 1 its edge (Drifts::covers), on the middle grid
std::vector<Tile> driftTiles(const Land& land, std::span<const Focus> foci);

/// Where a tile `size` metres across lies: its centre on the ground, sunk by `sink`, leaning as the ground
/// does there and turned a quarter turn or more by its cell, so its neighbours don't repeat it
struct Place {
  glm::vec3 position{0.0F};
  glm::quat rotation{1.0F, 0.0F, 0.0F, 0.0F};
};
Place tilePlace(const Land& land, float size, int32_t x, int32_t z, float sink);

// ---- the wind --------------------------------------------------------------------------------------

/// How a role sways in the wind: how far its top leans, degrees, in a wind of kSwayWindKmh, how often it
/// swings, a second, and how far from the camera it does, metres (in full to `full`, easing off to none at
/// `end`). Zero for what doesn't (rocks, stumps, dead wood, and what stands in tiles).
struct Sway {
  float lean = 0.0F;
  float hz   = 0.0F;
  float full = 0.0F;
  float end  = 0.0F;
  bool  any() const { return lean > 0.0F && end > 0.0F; }
};
Sway                   swayOf(std::string_view role);
inline constexpr float kSwayWindKmh = 30.0F;

/// What every plant's sway at one moment shares: the wind's push and way, and the time
struct SwayFrame {
  bool       on       = false;
  double     strength = 0.0, speed = 0.0, seconds = 0.0;
  glm::dvec2 toward{0.0};
  glm::vec3  down{0.0F}, across{0.0F};  ///< the axes its top tips about: across the wind, and along it
};
/// The wind of `wind` km/h from `windFrom` degrees (an azimuth as the sun's) at `seconds`
SwayFrame swayFrame(double wind, double windFrom, double seconds);
/// A copy drawn at `standing` (its place `place` with what is under it: its model's own turn), turned as
/// the place is about the place's base by the frame's wind, for a camera standing over `eye` (x, z)
glm::mat4 swayed(const SwayFrame& frame, Sway sway, const glm::mat4& place, const glm::mat4& standing, glm::vec2 eye);

/// The kit's roles the land plants, sorted: its layers', its grass's and its drifts'. What a kind doesn't
/// plant needn't be held (a model's maps are a few megabytes each)
std::vector<std::string> roles(const Land& land);

/// Where a layer's plants stand: per variant of the role (the kit's meshes for it, `variants` of them),
/// each plant's matrix: on the ground, turned about the vertical and scaled. `layerIndex` is its index in
/// layers(), so two layers of one land don't share their places.
std::vector<std::vector<glm::mat4>> scatter(const Land& land, const Layer& layer, uint32_t layerIndex, uint32_t variants);

/// How many plants scatter() places, about
uint64_t expectedCount(const Land& land, const Layer& layer);

// ---- what the planet's plants share with the land (planet_plants.hpp) --------------------------------

/// A hash of four numbers (PCG's output mix over a running sum): the same everywhere, so a seed's land is
uint32_t mix(uint32_t v);
uint32_t hash(uint32_t a, uint32_t b, uint32_t c, uint32_t d);
/// [0, 1) of a hash
float unit(uint32_t h);
/// The noise level above which a share `cover` of the ground lies
float coverLevel(float cover);

}  // namespace fv::plants
