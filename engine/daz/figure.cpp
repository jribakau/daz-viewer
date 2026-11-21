#include "engine/daz/figure.hpp"

#include "engine/core/cancel.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/parallel.hpp"
#include "engine/daz/dhdm.hpp"
#include "engine/daz/disk_cache.hpp"
#include "engine/daz/follow.hpp"
#include "engine/daz/layered.hpp"
#include "engine/daz/light.hpp"
#include "engine/daz/material.hpp"
#include "engine/daz/mesh.hpp"
#include "engine/daz/morph.hpp"
#include "engine/daz/preset.hpp"
#include "engine/daz/subdivide.hpp"
#include "engine/io/image_decode.hpp"
#include "engine/scene/color.hpp"
#include "engine/scene/strands.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <glm/gtc/matrix_transform.hpp>

#include <cctype>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <map>
#include <numeric>
#include <optional>
#include <unordered_map>
#include <span>
#include <thread>

namespace fv::daz {

namespace {
// DSON's lengths are centimetres; the scene's are metres
constexpr float kMetresPerCentimetre = 0.01f;
// a set of a vertex's influences: glTF's JOINTS_n and WEIGHTS_n hold four
constexpr size_t kInfluencesASet = 4;
// where a figure's morphs are, beside its .dsf, and the property formulas name a dial's value by
constexpr std::string_view kMorphsFolder = "Morphs";
constexpr std::string_view kDialValue    = "value";
// a dial nearer nothing than this moves nothing to see: a hundredth of a millimetre of a 10 cm delta
constexpr float kLeastDialValue = 1e-4f;
// what an item's copy of a body's dial has after its name in place of the dial's own tag
// ("RKS_Leyla_Head-0xa749f78" on the body, "-0xa749f80" on the eyes)
constexpr std::string_view kHexTag = "-0x";
// what the store keeps a mesh's binding to a body under, before the two geometries
constexpr std::string_view kBindingKey = "bound:";
// A binding kept on disk (AssetStore::cacheFolder): the kind its file is named by, and the version of
// how a mesh is bound. Bump it whenever bindToSurface, the limbs it binds within (limbsOf,
// limbOfName) or a mesh's strongest bones (addSkin) would bind the same files' meshes otherwise.
constexpr std::string_view kBindingCache        = "fit";
constexpr uint32_t         kBindingCacheVersion = 1;
// a geometry DAZ Studio subdivides (its `type`), and its boundary rule that sharpens a one-face corner
// too (its `edge_interpolation_mode`; edges_only keeps only boundary edges sharp)
constexpr std::string_view kSubdivisionSurface = "subdivision_surface";
constexpr std::string_view kSharpCorners       = "edges_and_corners";
// what DSON calls a node's definition's types: a figure, a bone of one, a light, and a node of its own
// (a prop, a group); a scene node with no definition is one of those
constexpr std::string_view kFigureType = "figure";
constexpr std::string_view kBoneType   = "bone";
constexpr std::string_view kLightType  = "light";
// dForce's: the settings of a simulated surface (a strand hair's material groups), the generator of a
// node's hairs before it renders, and the block their channels are in
constexpr std::string_view kSimulationSettings = "studio/simulation_settings/dynamic_simulation";
constexpr std::string_view kHairGenerator      = "studio/modifier/dynamic_generate_hair";
// the node's dForce Simulation modifier: its geometry is simulated (its strands settle)
constexpr std::string_view kSimulated        = "studio/modifier/dynamic_simulation";
constexpr std::string_view kModifierChannels = "studio_modifier_channels";
constexpr std::string_view kGrowsForRender   = "generates_for_render";
// Hair Generation Mode's: hairs about each guide, or grown over a surface by density (not yet drawn)
constexpr int kGrowAboutGuides = 0;
// PreRender Hair Bias and Gain where the file gives neither: DAZ's default, which leaves the hairs'
// spread about their guide as it is
constexpr double kNeutralHairBiasGain = 0.5;
// Collide where the file leaves it out: DAZ's default, on
constexpr double kCollidesUnlessOff = 1.0;
// The most hairs grown about guides in one strand hair, so a product can't run the machine out of
// memory: past it, each guide grows a share of its own (the old renderer's kMostHairsGrown)
constexpr double kMostHairsGrown = 500000.0;
// Strand hair's channels: a ribbon's width at the root and at the tip, millimetres
constexpr std::string_view kLineStartWidth      = "Line Start Width";
constexpr std::string_view kLineEndWidth        = "Line End Width";
constexpr float            kMetresPerMillimetre = 0.001f;
// A flat ribbon is this times a round strand's width, to cover as much seen across it (the old
// renderer's ribbonWidths)
constexpr float kRoundToFlat = std::numbers::pi_v<float> / 2.0f;
// A strand whose material says nothing of its tip tapers to this share of its root's width
constexpr float kDefaultTaper = 0.5f;
// The share of a strand its width grows in over from the root, and the longest it does that over,
// metres (the old renderer's: 6%, but no more than a centimetre, or a long hair's crown is thin)
constexpr float kRootFadeShare  = 0.06f;
constexpr float kRootFadeLength = 0.01f;
// The cells strand roots are filed in to find each one's nearest, metres; and roots nearer than
// this are one root drawn twice
constexpr float kRootCell = 0.005f;
constexpr float kSameRoot = 1e-7f;
constexpr int   kCellBits = 21;  // a cell coordinate's, in a key: +-5 km of half-centimetre cells
constexpr int   kCellMask = (1 << kCellBits) - 1;
// a scene's nodes nested deeper than this are a loop of parents, and stop there
constexpr size_t kMostNodeDepth = 256;
// a polygon's row in a polylist: its polygon group, its material group, then its corners; a strand's
// in a polyline_list likewise, then its points
constexpr size_t kPolygonHead  = 2;
constexpr size_t kPolylineHead = 2;
constexpr size_t kTriangle     = 3;
// How many texels a hair's root-to-tip colour is drawn in, root to tip: its blend's curve, smooth
constexpr uint32_t kHairGradientTexels = 64;
// an RGBA8 texel: its bytes, and where its alpha is
constexpr size_t kRgba  = 4;
constexpr size_t kAlpha = 3;
constexpr auto   kWhite = std::byte{0xFF};

// A DSON array of strings
std::vector<std::string> stringsOf(std::optional<Element> array) {
  std::vector<std::string> out;
  simdjson::dom::array     items;
  if(array && array->get_array().get(items) == simdjson::SUCCESS)
    for(const Element item : items) {
      std::string_view text;
      if(item.get_string().get(text) == simdjson::SUCCESS)
        out.emplace_back(text);
    }
  return out;
}

// A table a member of `e` holds in its "values" ("vertices": {"count": n, "values": [...]})
std::optional<Element> valuesOf(Element e, std::string_view key) {
  const auto holder = member(e, key);
  return holder ? member(*holder, "values") : std::nullopt;
}

// A strand hair's polylines (a geometry's polyline_list): each a row of its polygon group, its
// material group, then its points
struct Polylines {
  std::vector<uint32_t> start;       ///< strand i is points[start[i]] up to start[i + 1]
  std::vector<uint32_t> points;      ///< into the positions
  std::vector<uint32_t> materialOf;  ///< each strand's material group
  std::vector<uint32_t> groupOf;     ///< and its polygon group, which names the bone a strand without weights goes with
  size_t                count() const { return start.empty() ? 0 : start.size() - 1; }
};

// The hairs DAZ grows about each guide of a strand hair's material group before it renders (its dForce
// settings' PreRender Hairs Per Guide): copies of the guide, each a spot across it and out from the
// head within a radius, spreading or closing toward the tip by its tip separation's bias and gain
struct Growth {
  uint32_t perGuide      = 0;
  float    radius        = 0.0f;  ///< metres
  float    tipSeparation = 0.0f;  ///< the radius's change at the tip, a share of it
  float    bias          = 0.5f;
  float    gain          = 0.5f;
  uint32_t seed          = 0;
};

// What a strand hair's material group does by its dForce settings: the hairs it grows, and how it settles
struct GroupHair {
  std::optional<Growth>                   growth;
  std::optional<scene::Strands::Dynamics> dynamics;
};

// A modifier's channels (its studio_modifier_channels block), each its current value over its value,
// over `into`'s: a number, or a yes or no as 1 or 0
void takeModifierChannels(Element modifier, std::map<std::string, double, std::less<>>& into) {
  simdjson::dom::array extras;
  if(const auto extra = member(modifier, "extra"); !extra || extra->get_array().get(extras) != simdjson::SUCCESS)
    return;
  for(const Element block : extras) {
    simdjson::dom::array channels;
    if(textOf(block, "type") != kModifierChannels || !member(block, "channels")
       || member(block, "channels")->get_array().get(channels) != simdjson::SUCCESS)
      continue;
    for(const Element holder : channels) {
      const auto channel = member(holder, "channel");
      if(!channel)
        continue;
      const auto value = member(*channel, "current_value") ? member(*channel, "current_value") : member(*channel, "value");
      double number = 0.0;
      bool   on     = false;
      if(value && value->get_double().get(number) == simdjson::SUCCESS)
        into[std::string(textOf(*channel, "id"))] = number;
      else if(value && value->get_bool().get(on) == simdjson::SUCCESS)
        into[std::string(textOf(*channel, "id"))] = on ? 1.0 : 0.0;
    }
  }
}

// Whether a modifier's extra blocks hold one of `type`, with its `flag` set where one is named
bool hasExtra(Element modifier, std::string_view type, std::string_view flag = {}) {
  simdjson::dom::array extras;
  if(const auto extra = member(modifier, "extra"); extra && extra->get_array().get(extras) == simdjson::SUCCESS)
    for(const Element block : extras)
      if(textOf(block, "type") == type) {
        bool set = false;
        if(flag.empty() || (member(block, flag) && member(block, flag)->get_bool().get(set) == simdjson::SUCCESS && set))
          return true;
      }
  return false;
}

// A strand hair's DAZ-made hairs a step of its hash: SplitMix64's mix, and its top 53 bits as a share
// of 1 (the old renderer's growth draws)
uint64_t splitmix(uint64_t x) {
  x += 0x9e3779b97f4a7c15ull;
  x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
  x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
  return x ^ (x >> 31);
}
double unitOf(uint64_t h) {
  constexpr int kShare = 11;  // the bits under a double's 53
  return double(h >> kShare) * 0x1p-53;
}

// The median distance between a strand's root and its nearest neighbour's, in the cage's units: how
// wide a strand is where its material doesn't say
float rootSpacing(std::span<const glm::vec3> cage, const Polylines& lines) {
  const auto cellOf = [](const glm::vec3& p, int dx, int dy, int dz) {
    const auto at = [](float x, int d) { return (int64_t(std::floor(x / kRootCell)) + d) & kCellMask; };
    return at(p.x, dx) << (2 * kCellBits) | at(p.y, dy) << kCellBits | at(p.z, dz);
  };
  std::unordered_map<int64_t, std::vector<uint32_t>> grid;
  for(size_t l = 0; l < lines.count(); ++l)
    grid[cellOf(cage[lines.points[lines.start[l]]], 0, 0, 0)].push_back(lines.points[lines.start[l]]);
  std::vector<float> nearest;
  for(size_t l = 0; l < lines.count(); ++l) {
    const glm::vec3 root = cage[lines.points[lines.start[l]]];
    float           best = std::numeric_limits<float>::max();
    for(int dx = -1; dx <= 1; ++dx)
      for(int dy = -1; dy <= 1; ++dy)
        for(int dz = -1; dz <= 1; ++dz)
          if(const auto cell = grid.find(cellOf(root, dx, dy, dz)); cell != grid.end())
            for(const uint32_t other : cell->second)
              if(const float d = glm::distance(root, cage[other]); d > kSameRoot && d < best)
                best = d;
    if(best < std::numeric_limits<float>::max())
      nearest.push_back(best);
  }
  if(nearest.empty())
    return 0.0f;
  std::ranges::nth_element(nearest, nearest.begin() + ptrdiff_t(nearest.size() / 2));
  return nearest[nearest.size() / 2];
}

// A ribbon's widths at the root and the tip, metres: its material's Line Start Width as a flat
// ribbon's (kRoundToFlat), tapering as its Line End Width does; the roots' `spacing` where it has none
// (the old renderer's ribbonWidths)
glm::vec2 ribbonWidths(std::optional<double> start, std::optional<double> end, float spacing) {
  const bool  authored = start && *start > 0.0;
  const float root     = authored ? float(*start) * kMetresPerMillimetre * kRoundToFlat : spacing;
  const float taper    = authored && end && *end >= 0.0 ? std::min(1.0f, float(*end / *start)) : kDefaultTaper;
  return {root, root * taper};
}

// A geometry's polygons, or its strands, and the names of its material groups (and its polygon
// groups')
struct Geometry {
  PolygonMesh              mesh;
  Polylines                strands;  ///< none for a mesh of polygons
  std::vector<std::string> groups;
  std::vector<std::string> polygonGroups;
};

std::expected<Geometry, std::string> readGeometry(Element entry, std::string_view name) {
  Geometry             out;
  const auto           vertices = valuesOf(entry, "vertices");
  const auto           polygons = valuesOf(entry, "polylist");
  const auto           lines    = valuesOf(entry, "polyline_list");
  simdjson::dom::array rows;
  const bool noPolygons = !polygons || polygons->get_array().get(rows) != simdjson::SUCCESS || rows.size() == 0;
  if(!vertices || (!polygons && !lines))
    return std::unexpected(std::format("geometry {} has no vertices, polygons or strands", name));
  bool fits         = eachRow(*vertices, [&](std::span<const double> row) {
    out.mesh.positions.push_back(row.size() >= 3 ? glm::vec3(float(row[0]), float(row[1]), float(row[2])) : glm::vec3(0.0f));
  });
  out.groups        = stringsOf(valuesOf(entry, "polygon_material_groups"));
  out.polygonGroups = stringsOf(valuesOf(entry, "polygon_groups"));
  // strand hair: polylines, where there are no polygons; a strand of under two points, or through a
  // point that isn't there, draws nothing and is left out
  if(noPolygons && lines) {
    Polylines& strands = out.strands;
    strands.start.push_back(0);
    const size_t count = out.mesh.positions.size();
    fits               = fits
                         && eachRow(
                             *lines,
                             [&](std::span<const double> row) {
                 if(row.size() < kPolylineHead + 2)
                   return;
                 for(size_t c = kPolylineHead; c < row.size(); ++c)
                   if(!(row[c] >= 0.0 && row[c] < double(count)))
                     return;
                 strands.groupOf.push_back(uint32_t(row[0]));
                 strands.materialOf.push_back(uint32_t(row[1]));
                 for(size_t c = kPolylineHead; c < row.size(); ++c)
                   strands.points.push_back(uint32_t(row[c]));
                 strands.start.push_back(uint32_t(strands.points.size()));
                             },
                             kMostStrandCells);
    if(!fits)
      return std::unexpected(std::format("geometry {}'s vertices or strands aren't tables of numbers", name));
    if(strands.count() == 0)
      return std::unexpected(std::format("geometry {} has no strands of two points or more", name));
    return out;
  }
  if(!polygons)
    return std::unexpected(std::format("geometry {} has no polygons", name));
  out.mesh.polygonStart.push_back(0);
  fits = fits && eachRow(*polygons, [&](std::span<const double> row) {
           if(row.size() < kPolygonHead + kTriangle)
             return;
           out.mesh.materialOf.push_back(uint32_t(row[1]));
           for(size_t c = kPolygonHead; c < row.size(); ++c)
             out.mesh.corners.push_back(uint32_t(row[c]));
           out.mesh.polygonStart.push_back(uint32_t(out.mesh.corners.size()));
         });
  if(!fits)
    return std::unexpected(std::format("geometry {}'s vertices or polygons aren't tables of numbers", name));
  for(const uint32_t corner : out.mesh.corners)
    if(corner >= out.mesh.positions.size())
      return std::unexpected(
          std::format("geometry {} has a polygon on vertex {} of {}", name, corner, out.mesh.positions.size()));
  return out;
}

UvSet readUvSet(Element entry) {
  UvSet out;
  if(const auto uvs = valuesOf(entry, "uvs"))
    eachRow(*uvs, [&](std::span<const double> row) {
      // DSON's v runs up the image, as OpenGL's: the renderer's runs down it
      out.uvs.push_back(row.size() >= 2 ? glm::vec2(float(row[0]), 1.0f - float(row[1])) : glm::vec2(0.0f));
    });
  if(const auto corners = member(entry, "polygon_vertex_indices"))
    eachRow(*corners, [&](std::span<const double> row) {
      if(row.size() >= 3)
        out.atCorner[uint64_t(row[0]) << 32 | uint64_t(row[1])] = uint32_t(row[2]);
    });
  return out;
}

// `opacity`'s grey (an RGBA8 image's red) as `base`'s alpha (RGBA8), level by level, each read from
// the nearest texel of its level of the same width, or its largest
void takeAlpha(scene::Image& base, const scene::Image& opacity) {
  uint32_t width = base.width, height = base.height;
  for(std::vector<std::byte>& level : base.levels) {
    uint32_t                      fromWidth = opacity.width, fromHeight = opacity.height;
    const std::vector<std::byte>* from = &opacity.levels.front();
    for(uint32_t w = opacity.width, h = opacity.height; const auto& candidate : opacity.levels) {
      if(w == width && h == height) {
        from = &candidate, fromWidth = w, fromHeight = h;
        break;
      }
      w = std::max(w / 2, 1u), h = std::max(h / 2, 1u);
    }
    for(uint32_t y = 0; y < height; ++y)
      for(uint32_t x = 0; x < width; ++x) {
        const size_t sx = size_t(x) * fromWidth / width, sy = size_t(y) * fromHeight / height;
        level[(size_t(y) * width + x) * kRgba + kAlpha] = (*from)[(sy * fromWidth + sx) * kRgba];
      }
    width = std::max(width / 2, 1u), height = std::max(height / 2, 1u);
  }
}

// A path a script or a scene file names, as a library path: forward slashes, no leading one
std::string libraryPathOf(std::string_view path) {
  std::string out(path);
  std::ranges::replace(out, '\\', '/');
  out.erase(0, out.find_first_not_of('/'));
  return out;
}

// A library path as paths are told apart: lower case too (Windows' folders don't tell case apart, and
// DAZ's scripts and scene files write the same file either way)
std::string pathKey(std::string_view path) {
  std::string key = libraryPathOf(path);
  std::ranges::transform(key, key.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  return key;
}

// An add-on a character's post-load script loads (Genesis 9's eyes), and the material presets it puts
// on it, as library paths
struct Addon {
  std::string              file;
  std::vector<std::string> presets;
};

// The add-ons `duf`'s scene_post_load_script names (Character Addon Loader.dse's settings)
std::vector<Addon> addonsOf(const DsonFile& duf) {
  std::vector<Addon>   out;
  simdjson::dom::array extras;
  const auto           scene = member(duf.root(), "scene");
  const auto           extra = scene ? member(*scene, "extra") : std::nullopt;
  if(!extra || extra->get_array().get(extras) != simdjson::SUCCESS)
    return out;
  // settings nest as {"type": "settings", "value": {...}}
  const auto valueOf = [](std::optional<Element> e, std::string_view key) -> std::optional<Element> {
    const auto held = e ? member(*e, key) : std::nullopt;
    return held ? member(*held, "value") : std::nullopt;
  };
  for(const Element block : extras) {
    const auto            settings = member(block, "settings");
    simdjson::dom::object addons;
    if(const auto held = valueOf(settings, "PostLoadAddons"); !held || held->get_object().get(addons) != simdjson::SUCCESS)
      continue;
    for(const auto field : addons) {
      const auto value = member(field.value, "value");
      if(!value || textOf(*value, "AssetFile").empty())
        continue;
      Addon                 addon{.file = libraryPathOf(textOf(*value, "AssetFile"))};
      simdjson::dom::object presets;
      if(const auto held = valueOf(value, "Presets"); held && held->get_object().get(presets) == simdjson::SUCCESS)
        for(const auto preset : presets)
          if(const auto file = member(preset.value, "value"); file && !textOf(*file, "PresetFile").empty())
            addon.presets.push_back(libraryPathOf(textOf(*file, "PresetFile")));
      out.push_back(std::move(addon));
    }
  }
  return out;
}

// A texture a material reads: an image, or a base colour image with a cut-out's grey as its alpha
struct ImageKey {
  std::string path;     ///< empty: a white image under `opacity`
  std::string opacity;  ///< empty: none
  bool        srgb                               = true;
  auto        operator<=>(const ImageKey&) const = default;
};

// Where a material's texture reads an image yet to be decoded
struct PendingTexture {
  enum class Slot : uint8_t { BaseColor, Normal, Emissive };
  uint32_t material = 0;
  Slot     slot     = Slot::BaseColor;
  ImageKey key;
};

class Builder {
public:
  Builder(AssetStore& store, const LoadOptions& options)
      : m_store(store)
      , m_options(options) {}

  LoadedAsset out;

  /// Reads `dufs` (the asset's .duf and what it wears) into the store beside each other, then the files
  /// their scenes' nodes are defined in, their geometries and the UV sets their materials name, rather
  /// than one by one as their nodes are placed (a set's 29 geometry files are 146 MB of JSON)
  void readAhead(std::span<const std::string> dufs) {
    core::parallelFor(dufs.size(), core::backgroundThreads(), [&](size_t i) {
      core::throwIfStopped(m_options.stop);
      (void)m_store.file(dufs[i]);
    });
    std::vector<std::string> files;
    for(const std::string& file : dufs) {
      const auto duf   = m_store.file(file);
      const auto scene = duf ? member((*duf)->root(), "scene") : std::nullopt;
      if(!scene)
        continue;
      const auto add = [&](std::string_view uri) {
        if(const auto ref = parseRef(uri, (*duf)->name());
           ref && ref->file != (*duf)->name() && !std::ranges::contains(files, ref->file))
          files.push_back(ref->file);
      };
      simdjson::dom::array nodes, materials, geometries;
      if(const auto held = member(*scene, "nodes"); held && held->get_array().get(nodes) == simdjson::SUCCESS)
        for(const Element node : nodes) {
          add(textOf(node, "url"));
          if(const auto list = member(node, "geometries"); list && list->get_array().get(geometries) == simdjson::SUCCESS)
            for(const Element geometry : geometries)
              add(textOf(geometry, "url"));
        }
      if(const auto held = member(*scene, "materials"); held && held->get_array().get(materials) == simdjson::SUCCESS)
        for(const Element material : materials)
          add(textOf(material, "uv_set"));
    }
    core::parallelFor(files.size(), core::backgroundThreads(), [&](size_t i) {
      core::throwIfStopped(m_options.stop);
      (void)m_store.file(files[i]);
    });
  }

  /// The .duf at `file`, the next item: each of its nodes' geometries, with the materials its scene
  /// gives them
  std::string addDuf(const std::string& file) {
    const auto duf = m_store.file(file);
    if(!duf)
      return duf.error();
    const auto scene = member((*duf)->root(), "scene");
    if(!scene)
      return std::format("{} holds no scene: an asset alone isn't loaded yet", file);
    // its materials, none when it has none (a default simdjson array can't be walked)
    std::vector<Element> materials;
    simdjson::dom::array nodes, list;
    if(const auto held = member(*scene, "materials"); held && held->get_array().get(list) == simdjson::SUCCESS)
      for(const Element material : list)
        materials.push_back(material);
    if(const auto held = member(*scene, "nodes"); !held || held->get_array().get(nodes) != simdjson::SUCCESS)
      return std::format("{} has no nodes", file);
    // the dials the asset's scene sets (a character's shape), by the id their files give them
    simdjson::dom::array modifiers;
    if(const auto held = member(*scene, "modifiers"); m_items == 0 && held && held->get_array().get(modifiers) == simdjson::SUCCESS)
      for(const Element modifier : modifiers)
        if(const auto channel = member(modifier, "channel")) {
          const std::string_view url = textOf(modifier, "url");
          m_dials.emplace_back(decodeUri(url.substr(url.find('#') + 1)),
                               float(numberOf(*channel, "current_value", numberOf(*channel, "value"))));
        }
    // its nodes by id, so each is placed after its parent
    std::unordered_map<std::string, Element> byId;
    for(const Element node : nodes)
      byId.try_emplace(std::string(textOf(node, "id")), node);
    for(const Element node : nodes)
      placeNode(**duf, node, byId, materials);
    ++m_items;
    return {};
  }

  /// The skeleton's pose: each bone's channels as the files set them, `values` over them, then its
  /// formulas; the model's nodes at rest, and the pose, one a node
  void shapeAndPose(const AssetRequest& request) {
    if(m_rig.bones.empty())
      return;
    std::vector<BoneChannels> channels;
    for(const Bone& bone : m_rig.bones)
      channels.push_back(bone.channels);
    size_t unknown = 0;
    for(const PoseValue& value : request.pose) {
      const auto bone = m_rig.find(value.bone);
      float*     to   = bone ? channels[*bone].at(value.motion, value.axis) : nullptr;
      if(to)
        *to = value.value;
      else
        ++unknown;
    }
    if(unknown > 0)
      note(std::format("{} of its pose's values are for bones or channels it hasn't", unknown));
    if(m_rig.unread > 0)
      note(std::format("{} of its skeleton's formulas aren't evaluated yet", m_rig.unread));

    // every channel: the bones', and the dials of its Morphs folder at their own values, the files'
    // and the request's over them; and the formulas over them all
    ChannelValues values;
    for(const Formula& formula : m_rig.formulas)
      values.add(formula);
    giveOwn(m_rig, channels, values);
    std::shared_ptr<const MorphIndex> morphs;
    if(!m_morphFolder.empty()) {
      morphs = indexMorphs(m_store, m_morphFolder);
      for(const MorphDial& dial : morphs->dials) {
        const ChannelKey key = channelKey(dial.id, kDialValue);
        values.setOwn(key, dial.value);
        if(dial.limits)
          values.setLimits(key, dial.limits->first, dial.limits->second);
      }
      for(const Formula& formula : morphs->formulas)
        values.add(formula);
    }
    for(const auto& [id, value] : m_dials)
      values.setOwn(channelKey(id, kDialValue), value);
    std::vector<std::string> unknownDials;
    for(const auto& [name, value] : request.morphs) {
      if(const MorphDial* dial = morphs ? morphs->find(name) : nullptr)
        values.setOwn(channelKey(dial->id, kDialValue), value);
      else
        unknownDials.push_back(name);
    }
    if(!unknownDials.empty())
      note(std::format("its morphs {} aren't in its Morphs folder", unknownDials.front())
           + (unknownDials.size() > 1 ? std::format(" and {} more", unknownDials.size() - 1) : ""));

    // its shape: each of its meshes moved by its dials' deltas, its joints by their formulas, and
    // what it wears fitted to it
    if(morphs)
      shape(*morphs, values);
    moveJoints(m_rig, values);
    fit();
    restAgain();
    const std::vector<glm::mat4> locals = boneLocals(m_rig, drivenChannels(m_rig, values), kMetresPerCentimetre);
    out.pose                            = {out.model.nodes[0].local};
    out.pose.insert(out.pose.end(), locals.begin(), locals.end());
  }

  // The figure's own meshes, each moved by the deltas of each dial for a mesh of its size, times the
  // dial's value, and made into triangles again
  void shape(const MorphIndex& morphs, ChannelValues& values) {
    // the dials that move anything, and their weights
    for(const MorphDial& dial : morphs.dials)
      if(dial.vertexCount > 0)
        if(const float weight = values.value(channelKey(dial.id, kDialValue)); std::abs(weight) >= kLeastDialValue)
          m_moving.emplace_back(&dial, weight);
    for(Shaped& shaped : m_shaped) {
      size_t moved = 0;
      for(const auto& [dial, weight] : m_moving) {
        if(dial->vertexCount != shaped.mesh.positions.size())
          continue;
        const auto deltas = readDeltas(m_store, *dial);
        if(!deltas) {
          note(deltas.error());
          continue;
        }
        for(const auto& [vertex, delta] : *deltas)
          shaped.mesh.positions[vertex] += weight * delta;
        if(shaped.subdivision && !dial->hdFile.empty())
          addHd(shaped.mesh, *shaped.subdivision, *dial, weight);
        ++moved;
      }
      out.shapedBy += moved;
      if(moved > 0)
        redraw(shaped.set, shaped.mesh, shaped.uvs, shaped.groups);
    }
  }

  // A dial's HD detail on a subdivided mesh, for the levels it is refined to: the detail's file mapped,
  // and the levels past those passed over
  void addHd(const PolygonMesh& cage, scene::Subdivision& subdivision, const MorphDial& dial, float weight) {
    const auto path = m_store.library().find(dial.hdFile);
    if(!path)
      return note(std::format("{}'s HD detail {} isn't in the library", dial.id, dial.hdFile));
    const core::MappedFile mapped = core::MappedFile::open(*path);
    if(!mapped.ok())
      return note(mapped.error());
    const auto morph = readDhdm(mapped.bytes(), uint32_t(subdivision.levels.size()));
    if(!morph)
      return note(std::format("{}: {}", dial.hdFile, morph.error()));
    if(morph->faceCount != cage.polygonCount())
      return note(std::format("{}'s HD detail is for a mesh of {} faces, not {}", dial.id, morph->faceCount, cage.polygonCount()));
    if(const size_t dropped = addDetail(subdivision, cage, *morph, weight * kMetresPerCentimetre); dropped > 0)
      note(std::format("{} of {}'s HD edits are for faces its mesh hasn't", dropped, dial.id));
    ++out.detailedBy;
  }

  // A mesh's vertex set drawn again from its polygons' positions: a subdivision surface's or a strand
  // hair's cage, else its triangles
  void redraw(uint32_t set, const PolygonMesh& mesh, const std::optional<UvSet>& uvs, size_t groups) {
    if(const scene::ModelVertices& drawn = out.model.vertices[set]; drawn.subdivision || drawn.strands) {
      std::vector<glm::vec3>& cage = out.model.vertices[set].vertices.positions;
      for(size_t p = 0; p < cage.size(); ++p)
        cage[p] = mesh.positions[p] * kMetresPerCentimetre;
    } else
      out.model.vertices[set].vertices = triangulate(mesh, uvs ? &*uvs : nullptr, groups, kMetresPerCentimetre).vertices;
  }

  // What it wears fitted to its shape, as DAZ Studio's auto-follow fits it: each vertex bound to the
  // closest point of the body at rest (of its own limb), and moved as that point is by the body's
  // dials, but by the item's own copy of a dial where it has one (a character's head for her eyes);
  // a rigid group (an eyeball) as one block. An item's own bones (a skirt's) go where the body under
  // their joints does.
  void fit() {
    if(m_shaped.empty() || m_moving.empty())
      return;
    const Shaped&          body = m_shaped.front();
    std::vector<glm::vec3> shift(body.base.size());
    for(size_t v = 0; v < shift.size(); ++v)
      shift[v] = body.mesh.positions[v] - body.base[v];
    const std::vector<Limb> boneLimbs   = limbsOf(m_rig);
    const auto              limbsOfMesh = [&](const std::vector<uint32_t>& strongest) {
      std::vector<Limb> limbs(strongest.size());
      for(size_t v = 0; v < limbs.size(); ++v)
        limbs[v] = boneLimbs[strongest[v]];
      return limbs;
    };
    const std::vector<Limb>       bodyLimbs = limbsOfMesh(body.strongest);
    const std::vector<glm::uvec3> triangles = trianglesOf(body.mesh);
    const SurfaceIndex            surface(body.base, triangles, bodyLimbs);

    for(Follower& follower : m_followers) {
      // what the body's dials move it by, but those it has its own copy of, which move it instead
      std::vector<glm::vec3> projected = shift;
      std::vector<glm::vec3> own(follower.mesh.positions.size(), glm::vec3(0.0f));
      const auto             copies = indexMorphs(m_store, follower.morphFolder);
      for(const auto& [dial, weight] : m_moving) {
        const MorphDial* copy = dial->vertexCount == shift.size() ? copyOf(*copies, *dial) : nullptr;
        if(!copy || copy->vertexCount != own.size())
          continue;
        const auto mine = readDeltas(m_store, *copy), theirs = readDeltas(m_store, *dial);
        if(!mine || !theirs) {
          note(mine ? theirs.error() : mine.error());
          continue;
        }
        for(const auto& [vertex, delta] : *mine)
          own[vertex] += weight * delta;
        for(const auto& [vertex, delta] : *theirs)
          projected[vertex] -= weight * delta;
        ++out.shapedBy;
      }
      const std::string      key     = std::format("{}{}|{}", kBindingKey, body.geometry, follower.geometry);
      const auto             binding = m_store.remember<std::vector<SurfacePoint>>(key, [&] {
        return std::make_shared<const std::vector<SurfacePoint>>(
            bindingOf(key, body.geometry, body.base.size(), follower.geometry, follower.mesh.positions.size(),
                      [&] { return bindToSurface(surface, follower.mesh.positions, limbsOfMesh(follower.strongest)); }));
      });
      std::vector<glm::vec3> followed(own.size());
      for(size_t v = 0; v < followed.size(); ++v)
        followed[v] = moveOf((*binding)[v], projected);
      if(follower.rigidity)
        holdRigid(*follower.rigidity, followed);
      for(size_t v = 0; v < followed.size(); ++v)
        follower.mesh.positions[v] += followed[v] + own[v];
      redraw(follower.set, follower.mesh, follower.uvs, follower.groups);
      ++out.fitted;
    }

    std::vector<glm::vec3> joints;
    std::vector<Limb>      jointLimbs;
    for(const uint32_t b : m_itemBones) {
      joints.push_back(m_rig.bones[b].center);
      jointLimbs.push_back(boneLimbs[b]);
    }
    const std::vector<SurfacePoint> under = bindToSurface(surface, joints, jointLimbs);
    for(size_t k = 0; k < under.size(); ++k)
      m_rig.bones[m_itemBones[k]].center += moveOf(under[k], shift);
  }

  // What the `points` vertices of a follower's geometry are bound to on the body's (of `bodies`
  // vertices), each its definition's "file#id": the disk cache's, where it holds them for the two
  // geometries' files as they are, else bound by `bind` and kept there
  std::vector<SurfacePoint> bindingOf(const std::string&                                key,
                                      const std::string&                                bodyGeometry,
                                      uint64_t                                          bodies,
                                      const std::string&                                followerGeometry,
                                      uint64_t                                          points,
                                      const std::function<std::vector<SurfacePoint>()>& bind) const {
    const auto stampOfGeometry = [&](const std::string& geometry) -> std::optional<FileStamp> {
      const auto file = m_store.library().find(std::string_view(geometry).substr(0, geometry.rfind('#')));
      return file ? stampOf(*file) : std::nullopt;
    };
    const auto bodyStamp = stampOfGeometry(bodyGeometry), followerStamp = stampOfGeometry(followerGeometry);
    if(m_store.cacheFolder().empty() || !bodyStamp || !followerStamp)
      return bind();
    const std::filesystem::path cache = cacheFile(m_store.cacheFolder(), kBindingCache, key);
    if(const auto bytes = readCache(cache)) {
      CacheReader               in(*bytes, kBindingCacheVersion, key);
      FileStamp                 heldBody, heldFollower;
      uint64_t                  heldBodies = 0;
      std::vector<SurfacePoint> bound;
      if(in.get(heldBody) && in.get(heldFollower) && in.get(heldBodies) && in.getAll(bound, points) && in.done()
         && heldBody == *bodyStamp && heldFollower == *followerStamp && heldBodies == bodies && bound.size() == points
         && std::ranges::all_of(bound, [&](const SurfacePoint& p) {
              return glm::all(glm::lessThan(glm::u64vec3(p.corners), glm::u64vec3(bodies)));
            }))
        return bound;
    }
    std::vector<SurfacePoint> bound = bind();
    CacheWriter               kept(kBindingCacheVersion, key);
    kept.put(*bodyStamp);
    kept.put(*followerStamp);
    kept.put(bodies);
    kept.putAll(std::span<const SurfacePoint>(bound));
    writeCache(cache, kept.bytes());
    return bound;
  }

  // An item's own copy of a body's dial, which DAZ's tools give the dial's name and a tag of its own
  // (kHexTag), in a file of the dial's name
  static const MorphDial* copyOf(const MorphIndex& copies, const MorphDial& dial) {
    if(const MorphDial* found = copies.find(dial.id))
      return found;
    if(const size_t tag = dial.id.rfind(kHexTag); tag != std::string::npos)
      if(const MorphDial* found = copies.find(std::string_view(dial.id).substr(0, tag)))
        return found;
    return dial.name.empty() ? nullptr : copies.find(dial.name);
  }

  // The skeleton's rest where its joints have moved: each bone's node in its parent, and every skin
  // bound at its joints' centres, its meshes having been shaped or fitted to them
  void restAgain() {
    for(size_t b = 0; b < m_rig.bones.size(); ++b) {
      const Bone&     bone         = m_rig.bones[b];
      const glm::vec3 parent       = bone.parent ? m_rig.bones[*bone.parent].center : glm::vec3(0.0f);
      out.model.nodes[b + 1].local = glm::translate(glm::mat4(1.0f), (bone.center - parent) * kMetresPerCentimetre);
    }
    for(scene::Skin& skin : out.model.skins)
      for(size_t j = 0; j < skin.joints.size(); ++j)
        skin.inverseBinds[j] = glm::translate(glm::mat4(1.0f), -m_rig.bones[skin.joints[j] - 1].center * kMetresPerCentimetre);
  }

  /// Subdivides the SubD geometries read, beside each other: each set's refinement, and its parts'
  /// triangles of it
  void subdivideAll() {
    std::vector<Subdivided> made(m_subdividing.size());
    core::parallelFor(m_subdividing.size(), core::backgroundThreads(), [&](size_t i) {
      core::throwIfStopped(m_options.stop);
      const Subdividing& s = m_subdividing[i];
      made[i] = subdivide(s.mesh, s.uvs ? &*s.uvs : nullptr, s.partOf.size(), m_options.subdivision, s.sharpCorners);
    });
    for(size_t i = 0; i < made.size(); ++i) {
      const Subdividing& s                  = m_subdividing[i];
      out.model.vertices[s.set].subdivision = made[i].subdivision;
      for(size_t g = 0; g < s.partOf.size(); ++g)
        if(s.partOf[g])
          out.model.parts[*s.partOf[g]].indices = std::move(made[i].groups[g]);
      for(Shaped& shaped : m_shaped)
        if(shaped.set == s.set)
          shaped.subdivision = made[i].subdivision;
    }
    m_subdividing.clear();
  }

  /// What each of a strand hair's material groups does by its geometry's dForce settings in the file's
  /// scene (`geometryId` its instance): the hairs it grows about its guides before it renders, where its
  /// node's render hair generator is on (one grown over a surface by density is noted, and grows none);
  /// and how it settles, where its node is simulated (its dForce Simulation modifier) and its dynamics'
  /// strength is above nothing.
  std::vector<GroupHair> hairOf(const DsonFile& duf, std::string_view geometryId, std::string_view nodeId, std::span<const std::string> groups) {
    std::vector<GroupHair> hair(groups.size());
    simdjson::dom::array   modifiers;
    if(const auto scene = member(duf.root(), "scene");
       !scene || !member(*scene, "modifiers") || member(*scene, "modifiers")->get_array().get(modifiers) != simdjson::SUCCESS)
      return hair;
    // a modifier's channels: its definition's, then its own
    const auto channelsOf = [&](Element modifier) {
      std::map<std::string, double, std::less<>> channels;
      std::optional<Element>                     definition;
      if(const auto ref = parseRef(textOf(modifier, "url"), duf.name()))
        if(const auto found = m_store.resolve(*ref, "modifier_library")) {
          definition = found->entry;
          takeModifierChannels(found->entry, channels);
        }
      takeModifierChannels(modifier, channels);
      return std::pair(std::move(channels), definition);
    };
    const auto parentIs = [&](Element modifier, std::string_view id) {
      const std::string_view parent = textOf(modifier, "parent");
      return decodeUri(parent.substr(parent.find('#') + 1)) == id;
    };
    bool forRender = false, simulated = false;
    for(const Element modifier : modifiers) {
      if(!parentIs(modifier, nodeId))
        continue;
      simulated = simulated || hasExtra(modifier, kSimulated);
      if(hasExtra(modifier, kHairGenerator)) {
        const auto [channels, definition] = channelsOf(modifier);
        if(definition && hasExtra(*definition, kHairGenerator, kGrowsForRender)) {
          const auto on = channels.find("Generate PreRender Hairs");
          forRender     = on == channels.end() || on->second != 0.0;
        }
      }
    }
    if(!forRender && !simulated)
      return hair;
    bool byDensity = false;
    for(const Element modifier : modifiers) {
      if(!parentIs(modifier, geometryId) || !hasExtra(modifier, kSimulationSettings))
        continue;
      const auto channels = channelsOf(modifier).first;
      const auto number   = [&](std::string_view id, double fallback) {
        const auto found = channels.find(id);
        return found == channels.end() ? fallback : found->second;
      };
      const auto unit = [&](std::string_view id, float fallback) {
        return float(std::clamp(number(id, fallback), 0.0, 1.0));
      };
      std::optional<Growth> growth;
      if(forRender && int(number("Hair Generation Mode", kGrowAboutGuides)) != kGrowAboutGuides) {
        if(!std::exchange(byDensity, true))
          note(std::format("{}: hairs grown over a surface by density aren't drawn yet", duf.name()));
      } else if(forRender) {
        growth = Growth{.perGuide = uint32_t(std::max(number("PreRender Hairs Per Guide", 0.0), 0.0)),
                        .radius = float(std::max(number("PreRender Hair Distribution Radius", 0.0), 0.0)) * kMetresPerCentimetre,
                        .tipSeparation = float(number("PreRender Hair Tip Separation", 0.0)),
                        .bias          = float(number("PreRender Hair Bias", kNeutralHairBiasGain)),
                        .gain          = float(number("PreRender Hair Gain", kNeutralHairBiasGain)),
                        .seed          = uint32_t(int64_t(number("PreRender Hair Seed", 0.0)))};
        if(growth->perGuide == 0 || growth->radius <= 0.0f)
          growth.reset();
      }
      std::optional<scene::Strands::Dynamics> dynamics;
      if(simulated) {
        const scene::Strands::Dynamics fallback;
        dynamics = scene::Strands::Dynamics{
            .shapeRoot = unit("Local Shape Constraint Stiffness", fallback.shapeRoot),
            .shapeTip  = unit("Local Shape Constraint Tip Stiffness", fallback.shapeTip),
            .shapeBias = unit("Local Shape Constraint Stiffness Bias", fallback.shapeBias),
            .shapeGain = unit("Local Shape Constraint Stiffness Gain", fallback.shapeGain),
            .bend      = unit("Bend Stiffness", fallback.bend),
            .damping   = unit("Damping", fallback.damping),
            .friction  = unit("Friction", fallback.friction),
            .offset = float(std::max(number("Collision Offset", fallback.offset / kMetresPerCentimetre), 0.0)) * kMetresPerCentimetre,
            .strength = unit("Dynamics Strength", fallback.strength),
            .collides = number("Collide", kCollidesUnlessOff) != 0.0};
        if(!(dynamics->strength > 0.0f))
          dynamics.reset();
      }
      for(const std::string& group : stringsOf(member(modifier, "groups")))
        if(const auto at = std::ranges::find(groups, group); at != groups.end()) {
          GroupHair& g = hair[size_t(at - groups.begin())];
          if(growth)
            g.growth = growth;
          if(dynamics)
            g.dynamics = dynamics;
        }
    }
    return hair;
  }

  /// Draws the strand hairs read as ribbons: each point's width from its strand's surface's Line Start
  /// and End Width (or, where they give none, the roots' spacing), growing in from nothing at the root;
  /// and each group's ribbons' triangles
  void makeRibbons() {
    for(Stranding& s : m_stranding) {
      scene::ModelVertices&         set     = out.model.vertices[s.set];
      const std::vector<glm::vec3>& cage    = set.vertices.positions;
      const Polylines&              lines   = s.strands;
      const float                   spacing = rootSpacing(cage, lines);
      // each material group's root and tip widths, from its part's surface
      std::vector<std::optional<glm::vec2>> widthOf(s.partOf.size());
      for(size_t g = 0; g < s.partOf.size(); ++g)
        if(s.partOf[g]) {
          const Channels& channels = m_surfaces[out.model.parts[*s.partOf[g]].material].channels;
          widthOf[g] = ribbonWidths(channels.number(kLineStartWidth), channels.number(kLineEndWidth), spacing);
        }
      auto strands    = std::make_shared<scene::Strands>();
      strands->start  = lines.start;
      strands->points = lines.points;
      strands->halfWidth.resize(lines.points.size());
      strands->along.resize(lines.points.size());
      for(size_t l = 0; l < lines.count(); ++l) {
        const uint32_t  first = lines.start[l], last = lines.start[l + 1];
        const glm::vec2 width =
            lines.materialOf[l] < widthOf.size() ? widthOf[lines.materialOf[l]].value_or(glm::vec2(0.0f)) : glm::vec2(0.0f);
        // the strand grows from nothing over the first share of it, but over no more than a length:
        // so the root isn't a full-width sheet, and a long hair's crown isn't left thin
        float length = 0.0f;
        for(uint32_t c = first; c + 1 < last; ++c)
          length += glm::distance(cage[lines.points[c]], cage[lines.points[c + 1]]);
        const float fade = length > kRootFadeLength / kRootFadeShare ? kRootFadeLength / length : kRootFadeShare;
        for(uint32_t c = first; c < last; ++c) {
          const float along = float(c - first) / float(last - first - 1);
          float       gate  = 1.0f;
          if(along < fade) {
            const float t = along / fade;
            gate          = t * t * (3.0f - 2.0f * t);
          }
          strands->along[c]     = along;
          strands->halfWidth[c] = (width.x + (width.y - width.x) * along) * 0.5f * gate;
        }
      }
      // the hairs DAZ grows about each guide before it renders: copies of it, each a spot of the half
      // disc across it and out from the head, kept the radius (spreading or closing toward the tip) off it
      const auto growthOf = [&](uint32_t g) {
        return g < s.hair.size() && s.hair[g].growth ? &*s.hair[g].growth : nullptr;
      };
      std::vector<uint32_t> materialOf = lines.materialOf;
      double                wanted     = 0.0;
      for(size_t l = 0; l < lines.count(); ++l)
        if(const Growth* growth = growthOf(lines.materialOf[l]))
          wanted += growth->perGuide;
      const double keep = wanted > kMostHairsGrown ? kMostHairsGrown / wanted : 1.0;
      if(wanted > 0.0)
        strands->shift.assign(strands->points.size(), glm::vec2(0.0f));
      for(size_t l = 0; l < lines.count() && wanted > 0.0; ++l) {
        const uint32_t g = lines.materialOf[l];
        if(!growthOf(g))
          continue;
        const Growth&  growth = *growthOf(g);
        const uint32_t first = lines.start[l], last = lines.start[l + 1];
        for(uint32_t k = 0; k < growth.perGuide; ++k) {
          const uint64_t h1 = splitmix(uint64_t(growth.seed) << 32 ^ uint64_t(l) << 8 ^ k), h2 = splitmix(h1);
          if(keep < 1.0 && unitOf(splitmix(h2)) >= keep)
            continue;
          const double    r = std::sqrt(unitOf(h1)), a = std::numbers::pi * unitOf(h2);
          const glm::vec2 spot(float(r * std::cos(a)), float(r * std::sin(a)));
          for(uint32_t c = first; c < last; ++c) {
            // copied out first: the vectors grow as they're read
            const uint32_t point = strands->points[c];
            const float    along = strands->along[c];
            const float    half  = strands->halfWidth[c];
            const float    spread =
                growth.radius * std::max(0.0f, 1.0f + growth.tipSeparation * scene::biasGain(along, growth.bias, growth.gain));
            strands->points.push_back(point);
            strands->along.push_back(along);
            strands->halfWidth.push_back(half);
            strands->shift.push_back(spot * spread);
          }
          strands->start.push_back(uint32_t(strands->points.size()));
          materialOf.push_back(g);
        }
      }
      for(size_t g = 0; g < s.partOf.size(); ++g)
        if(s.partOf[g])
          for(size_t l = 0; l < strands->strandCount(); ++l)
            if(materialOf[l] == g)
              strands->appendTriangles(l, out.model.parts[*s.partOf[g]].indices);
      // how each strand settles: its group's dForce settings, where its node is simulated
      std::vector<uint32_t> dynamicsAt(s.hair.size(), scene::Strands::kStill);
      for(size_t g = 0; g < s.hair.size(); ++g)
        if(s.hair[g].dynamics) {
          dynamicsAt[g] = uint32_t(strands->dynamics.size());
          strands->dynamics.push_back(*s.hair[g].dynamics);
        }
      if(!strands->dynamics.empty())
        for(const uint32_t g : materialOf)
          strands->dynamicsOf.push_back(g < dynamicsAt.size() ? dynamicsAt[g] : scene::Strands::kStill);
      set.strands = std::move(strands);
    }
    m_stranding.clear();
  }

  /// How many files have been read: the next one's item
  uint32_t items() const { return m_items; }
  /// Whether a node of that name came in with `item`
  bool hasNode(uint32_t item, std::string_view node) const {
    return std::ranges::any_of(m_surfaces, [&](const Surface& s) { return s.item == item && s.node == node; });
  }

  /// The material preset at `file` over the surfaces, `item` selected; one that lands on none is a note
  void addPreset(const std::string& file, uint32_t item) {
    const auto preset = m_store.file(libraryPathOf(file));
    if(!preset)
      return note(preset.error());
    if(applyPreset(m_store, **preset, m_surfaces, item).changed == 0)
      note(std::format("the material preset {} is for none of its surfaces", file));
  }

  /// Each surface's channels as the material the renderer draws, and the images it reads; an emitter
  /// whose light is a flux has it spread over its parts' area once they are shaped (spreadFluxes)
  void lowerSurfaces() {
    using Slot = PendingTexture::Slot;
    for(const Surface& surface : m_surfaces) {
      const Lowered  lowered = lower(surface.channels, surface.group);
      const uint32_t index   = uint32_t(out.model.materials.size());
      out.model.materials.push_back(lowered.material);
      // a strand hair's ribbons have UVs of their own (across, along), which its maps weren't made for:
      // its colours run root to tip along them instead
      if(surface.strands) {
        if(lowered.hair) {
          scene::Material& material = out.model.materials.back();
          material.baseColor        = glm::vec4(1.0f, 1.0f, 1.0f, material.baseColor.w);
          material.baseColorTexture = {.image  = hairGradient(*lowered.hair),
                                       .offset = glm::vec2(0.0f, 0.5f / float(kHairGradientTexels)),
                                       .scale = glm::vec2(1.0f, float(kHairGradientTexels - 1) / float(kHairGradientTexels))};
        }
      } else {
        if(lowered.images.baseColor || lowered.images.opacity)
          m_textures.push_back(
              {.material = index,
               .key = {.path = lowered.images.baseColor.value_or(""), .opacity = lowered.images.opacity.value_or("")}});
        if(lowered.images.normal)
          m_textures.push_back({.material = index, .slot = Slot::Normal, .key = {.path = *lowered.images.normal, .srgb = false}});
      }
      if(lowered.images.emissive)
        m_textures.push_back({.material = index, .slot = Slot::Emissive, .key = {.path = *lowered.images.emissive}});
      if(lowered.flux)
        m_fluxes.emplace_back(index, *lowered.flux);
    }
  }

  /// Each emitter whose light is a flux (lowerSurfaces) given it spread over its parts' area, as
  /// subdivided and shaped
  void spreadFluxes() {
    for(const auto& [index, flux] : m_fluxes) {
      scene::Material& material = out.model.materials[index];
      material.emissive         = emissiveOf(flux, areaOf(index), material.emitsFrontOnly);
    }
  }

  /// A hair's colours root to tip as an image a texel wide, the root's at the top, added to the
  /// model's: what its ribbons read along them
  /// @return its index
  uint32_t hairGradient(const HairBlend& hair) {
    scene::Image            image{.format = io::rgba8Format(true), .width = 1, .height = kHairGradientTexels};
    std::vector<std::byte>& texels = image.levels.emplace_back(size_t(kHairGradientTexels) * kRgba);
    for(uint32_t i = 0; i < kHairGradientTexels; ++i) {
      const uint32_t rgb    = scene::srgbFromLinear(hair.at(float(i) / float(kHairGradientTexels - 1)));
      texels[i * kRgba]     = std::byte(rgb >> 16);
      texels[i * kRgba + 1] = std::byte(rgb >> 8);
      texels[i * kRgba + 2] = std::byte(rgb);
      texels[i * kRgba + 3] = std::byte(0xff);
    }
    io::makeLevels(image, true);
    out.model.images.push_back(std::make_shared<const scene::Image>(std::move(image)));
    return uint32_t(out.model.images.size() - 1);
  }

  /// The area of the parts of material `index`, square metres, at rest: a subdivided set's as drawn
  double areaOf(uint32_t index) const {
    double                                     area = 0.0;
    std::map<uint32_t, std::vector<glm::vec3>> refined;  // each subdivided set's drawn positions, once
    for(const scene::Part& part : out.model.parts) {
      if(part.material != index)
        continue;
      const scene::ModelVertices&   set       = out.model.vertices[part.vertices];
      const std::vector<glm::vec3>* positions = &set.vertices.positions;
      if(set.subdivision || set.strands) {
        auto& drawn = refined[part.vertices];
        if(drawn.empty())
          drawn = set.subdivision ? scene::refine(*set.subdivision, set.vertices.positions).positions :
                                    scene::expandStrands(*set.strands, set.vertices.positions).positions;
        positions = &drawn;
      }
      for(size_t t = 0; t + 2 < part.indices.size(); t += kTriangle) {
        const glm::vec3 a = (*positions)[part.indices[t]], b = (*positions)[part.indices[t + 1]],
                        c = (*positions)[part.indices[t + 2]];
        area += 0.5 * double(glm::length(glm::cross(b - a, c - a)));
      }
    }
    return area;
  }

  /// An image the materials read (lowerSurfaces), decoded, or why it couldn't be
  struct DecodedImage {
    ImageKey                                 key;
    std::expected<scene::Image, std::string> image;
  };

  /// Decodes the images the materials read (lowerSurfaces), beside each other, the largest files
  /// first (an 8K map takes 2 s on a thread alone: begun last, it would hold the load up). Its helpers'
  /// work is late, as nothing but the end of the load waits on it; and it reads nothing else of the
  /// builder's, so it runs beside the meshes' subdividing and shaping.
  std::vector<DecodedImage> decodeImages() const {
    std::vector<DecodedImage> images;
    for(const PendingTexture& texture : m_textures)
      if(std::ranges::none_of(images, [&](const DecodedImage& d) { return d.key == texture.key; }))
        images.push_back({.key = texture.key});
    // a file's size stands for its decoding's work; a layered image's layers' aren't known, so it goes first
    const auto sizeOf = [&](const std::string& path) {
      if(path.starts_with(kLayeredImage))
        return std::numeric_limits<uintmax_t>::max() / 2;
      std::error_code unreadable;
      const auto      file = path.empty() ? std::nullopt : m_store.library().find(path);
      const uintmax_t size = file ? std::filesystem::file_size(*file, unreadable) : 0;
      return unreadable ? 0 : size;
    };
    std::vector<uintmax_t> work(images.size());
    for(size_t i = 0; i < images.size(); ++i)
      work[i] = sizeOf(images[i].key.path) + sizeOf(images[i].key.opacity);
    std::vector<size_t> order(images.size());
    std::iota(order.begin(), order.end(), size_t(0));
    std::ranges::stable_sort(order, std::greater<>(), [&](size_t i) { return work[i]; });
    core::parallelFor(
        order.size(), core::backgroundThreads(),
        [&](size_t i) {
          core::throwIfStopped(m_options.stop);
          images[order[i]].image = decode(images[order[i]].key);
        },
        core::Urgency::Late);
    return images;
  }

  /// Adds the images decodeImages() decoded to the model, and points the materials' textures at them
  void takeImages(std::vector<DecodedImage> decoded) {
    std::map<ImageKey, uint32_t> slot;
    for(DecodedImage& d : decoded) {
      if(!d.image) {
        out.notes.push_back(d.image.error());
        continue;
      }
      slot.emplace(d.key, uint32_t(out.model.images.size()));
      out.model.images.push_back(std::make_shared<const scene::Image>(std::move(*d.image)));
    }
    using Slot = PendingTexture::Slot;
    for(const PendingTexture& texture : m_textures) {
      scene::Material& material = out.model.materials[texture.material];
      const auto       found    = slot.find(texture.key);
      (texture.slot == Slot::Normal   ? material.normalTexture :
       texture.slot == Slot::Emissive ? material.emissiveTexture :
                                        material.baseColorTexture)
          .image = found == slot.end() ? std::nullopt : std::optional<uint32_t>(found->second);
    }
  }

private:
  void note(std::string text) { out.notes.push_back(std::move(text)); }

  // The skeleton `file`'s node_library defines, read once
  std::shared_ptr<const Skeleton> skeletonOf(const DsonFile& file) {
    auto& cached = m_skeletons[file.name()];
    if(!cached)
      if(auto read = readSkeleton(file))
        cached = std::make_shared<const Skeleton>(std::move(*read));
    return cached;
  }

  // A scene node of the file being read as a bone of the skeleton, its parent's first: a figure's
  // skeleton (the first figure's is the rig, with its formulas and the morphs beside it; another's is
  // added beside it; one that conforms to it, or an item's, follows its bones), a bone of one, or a
  // node of its own (a prop, a group, a light, a camera) at its definition's joint, moved by its
  // channels; then its geometries
  // @return its bone; none for a node that has none
  std::optional<uint32_t> placeNode(const DsonFile&                                 duf,
                                    Element                                         node,
                                    const std::unordered_map<std::string, Element>& byId,
                                    std::span<const Element>                        materials,
                                    size_t                                          depth = 0) {
    const std::string id(textOf(node, "id"));
    const std::string key = std::format("{}:{}", m_items, id);
    if(const auto done = m_sceneBone.find(key); done != m_sceneBone.end())
      return done->second;
    m_sceneBone[key] = std::nullopt;  // what a loop of parents meets

    // its parent: a node of this file, placed first; else a bone of the rig's (a hat an item puts on its head)
    std::optional<uint32_t> parent;
    std::string             parentKey;
    if(const std::string_view parentRef = textOf(node, "parent"); !parentRef.empty()) {
      const std::string parentId = decodeUri(parentRef.substr(parentRef.find('#') + 1));
      if(const auto found = byId.find(parentId); found != byId.end() && depth < kMostNodeDepth) {
        parent    = placeNode(duf, found->second, byId, materials, depth + 1);
        parentKey = std::format("{}:{}", m_items, parentId);
      } else
        parent = m_rig.find(parentId);
    }
    const auto                       ref = parseRef(textOf(node, "url"), duf.name());
    std::optional<AssetStore::Found> definition;
    if(ref)
      if(auto found = m_store.resolve(*ref, "node_library"))
        definition = std::move(*found);
    const std::string_view type = definition ? textOf(definition->entry, "type") : std::string_view();
    const std::string      name(textOf(node, "name", id));

    std::optional<uint32_t>         bone;
    std::shared_ptr<const Skeleton> skeleton;
    std::string                     figureKey;
    if(type == kFigureType) {
      skeleton  = skeletonOf(*definition->file);
      figureKey = key;
      // an item's figure, and one that conforms to the rig's, follow its bones
      if(skeleton && !(m_rigSource && (m_items > 0 || member(node, "conform_target")))) {
        bone = addFigure(*skeleton, *definition->file, key, parent);
        takeChannels(node, m_rig.bones[*bone].channels);
      } else if(m_rigSource)
        bone = m_rigRoot;
    } else if(type == kBoneType) {
      // a bone of a figure of this file's: the channels the scene sets on it
      if(const auto figure = m_figureOf.find(parentKey); figure != m_figureOf.end()) {
        figureKey = figure->second;
        if(const auto found = m_boneOfFigure.find({figureKey, ref->id}); found != m_boneOfFigure.end())
          bone = found->second;
      }
      if(!bone)
        bone = m_rig.find(ref->id);
      if(bone && m_items == 0)
        takeChannels(node, m_rig.bones[*bone].channels);
    } else {
      Bone own   = definition ? readBone(definition->entry) : Bone{};
      own.id     = id;
      own.name   = name;
      own.parent = parent;
      takeChannels(node, own.channels);
      m_rig.bones.push_back(std::move(own));
      bone = uint32_t(m_rig.bones.size() - 1);
      addBoneNode(*bone);
      // a light shines down its node's -Z; one that isn't drawn is counted by why
      if(type == kLightType) {
        const Element sources[] = {definition->entry, node};
        if(auto light = readLight(sources))
          out.model.lights.push_back({.light = *light, .node = *bone + 1});
        else
          ++m_unlit[light.error()];
      }
    }
    if(!figureKey.empty())
      m_figureOf[key] = figureKey;
    m_sceneBone[key] = bone;

    simdjson::dom::array geometries;
    if(const auto held = member(node, "geometries"); held && held->get_array().get(geometries) == simdjson::SUCCESS)
      for(const Element geometry : geometries)
        addGeometry(duf, geometry, materials, id, name, skeleton.get(), figureKey, bone);
    return bone;
  }

  // A figure's skeleton added to the rig, its root under `parent` (none: the model's root), its bones
  // known by the key of the scene's node for it: the first is the rig's own, with its formulas and the
  // morphs beside its file; another's bones are named apart, so a second copy of a figure poses as
  // its own scene node has it
  // @return its root's bone
  uint32_t addFigure(const Skeleton& skeleton, const DsonFile& file, const std::string& key, std::optional<uint32_t> parent) {
    const auto base = uint32_t(m_rig.bones.size());
    for(const Bone& definition : skeleton.bones) {
      Bone own   = definition;
      own.parent = definition.parent ? std::optional(base + *definition.parent) : parent;
      if(m_rigSource)
        own.id = std::format("{}/{}", key, definition.id);
      m_boneOfFigure[{key, definition.id}] = uint32_t(m_rig.bones.size());
      m_rig.bones.push_back(std::move(own));
      addBoneNode(uint32_t(m_rig.bones.size() - 1));
    }
    if(!m_rigSource) {
      m_rigSource    = &skeleton;
      m_rigRoot      = base;
      m_rig.formulas = skeleton.formulas;
      m_rig.unread   = skeleton.unread;
      // its morphs: the Morphs folder beside its .dsf
      const std::filesystem::path figure(std::u8string(file.name().begin(), file.name().end()));
      const std::u8string         folder = (figure.parent_path() / kMorphsFolder).generic_u8string();
      m_morphFolder                      = std::string(folder.begin(), folder.end());
    }
    return base;
  }

  // A model node for the rig's bone `b`, at rest in its parent (the model's root for the figure)
  void addBoneNode(uint32_t b) {
    const Bone&     bone   = m_rig.bones[b];
    const glm::vec3 parent = bone.parent ? m_rig.bones[*bone.parent].center : glm::vec3(0.0f);
    out.model.nodes.push_back({.name   = bone.id,
                               .parent = bone.parent ? *bone.parent + 1 : 0,
                               .local = glm::translate(glm::mat4(1.0f), (bone.center - parent) * kMetresPerCentimetre)});
  }

  // The rig's bone that an item's bone `b` moves with: the figure's of its id or name; the figure
  // itself for the item's root; else the item's own, added under the one its parent moves with
  uint32_t follow(const Skeleton& item, uint32_t b) {
    const Bone& bone = item.bones[b];
    if(const auto found = m_rig.find(bone.id))
      return *found;
    if(!bone.parent)
      return m_rigRoot;
    Bone own   = bone;
    own.parent = follow(item, *bone.parent);
    m_rig.bones.push_back(std::move(own));
    const auto added = uint32_t(m_rig.bones.size() - 1);
    addBoneNode(added);
    m_itemBones.push_back(added);
    return added;
  }

  // The skin a geometry's vertices are posed by, from its node weights: one a vertex set's vertex
  // (its polygon mesh's position's), each bone the figure's own (by `figureKey`) or the rig's it
  // follows; a vertex no bone holds goes with the figure's root, `root`
  // @return each of the polygon mesh's positions' strongest bone, the rig's
  std::vector<uint32_t> addSkin(const SkinWeights&        weights,
                                const Skeleton&           item,
                                const std::string&        figureKey,
                                uint32_t                  root,
                                std::span<const uint32_t> positionOf,
                                scene::ModelVertices&     set) {
    scene::Skin                            skin;
    std::unordered_map<uint32_t, uint16_t> jointOf;  // by rig bone
    const auto                             joint = [&](uint32_t bone) {
      const auto [at, added] = jointOf.try_emplace(bone, uint16_t(skin.joints.size()));
      if(added) {
        skin.joints.push_back(bone + 1);
        skin.inverseBinds.push_back(glm::translate(glm::mat4(1.0f), -m_rig.bones[bone].center * kMetresPerCentimetre));
      }
      return at->second;
    };
    // each of the skin's joints as the rig's bone
    std::vector<std::optional<uint32_t>> rigBone;
    for(const std::string& id : weights.joints) {
      if(const auto mine = m_boneOfFigure.find({figureKey, id}); mine != m_boneOfFigure.end()) {
        rigBone.push_back(mine->second);
        continue;
      }
      const auto own = item.find(id);
      rigBone.push_back(own ? std::optional(follow(item, *own)) : m_rig.find(id));
    }
    std::vector<std::vector<std::pair<uint16_t, float>>> ofVertex(positionOf.size());
    size_t                                               widest = 1;
    for(size_t v = 0; v < ofVertex.size(); ++v) {
      float sum = 0.0f;
      for(const auto& [j, weight] : weights.ofVertex[positionOf[v]])
        if(rigBone[j]) {
          ofVertex[v].emplace_back(joint(*rigBone[j]), weight);
          sum += weight;
        }
      if(sum <= 0.0f)
        ofVertex[v] = {{joint(root), 1.0f}};
      std::ranges::sort(ofVertex[v], std::ranges::greater{}, &std::pair<uint16_t, float>::second);
      widest = std::max(widest, ofVertex[v].size());
    }
    // four a set, the strongest first
    const size_t sets = (widest + kInfluencesASet - 1) / kInfluencesASet;
    set.influences.assign(sets, scene::Influences{.joints = std::vector<glm::u16vec4>(ofVertex.size(), glm::u16vec4(0)),
                                                  .weights = std::vector<glm::vec4>(ofVertex.size(), glm::vec4(0.0f))});
    for(size_t v = 0; v < ofVertex.size(); ++v)
      for(size_t k = 0; k < ofVertex[v].size(); ++k) {
        set.influences[k / kInfluencesASet].joints[v][glm::length_t(k % kInfluencesASet)]  = ofVertex[v][k].first;
        set.influences[k / kInfluencesASet].weights[v][glm::length_t(k % kInfluencesASet)] = ofVertex[v][k].second;
      }
    if(!weights.dualQuaternion.empty())
      for(const uint32_t position : positionOf)
        set.dualQuaternion.push_back(weights.dualQuaternion[position]);
    set.skin = uint32_t(out.model.skins.size());
    out.model.skins.push_back(std::move(skin));

    std::vector<uint32_t> strongest(weights.ofVertex.size(), 0);
    for(size_t p = 0; p < strongest.size(); ++p) {
      float most = 0.0f;
      for(const auto& [j, weight] : weights.ofVertex[p])
        if(rigBone[j] && weight > most) {
          most         = weight;
          strongest[p] = *rigBone[j];
        }
    }
    return strongest;
  }

  // A node's geometry: a figure's skinned to its skeleton, else placed rigidly at the node's bone
  // `placedAt` (a prop), its vertices about the bone's joint
  void addGeometry(const DsonFile&          duf,
                   Element                  instance,
                   std::span<const Element> materials,
                   const std::string&       nodeId,
                   const std::string&       node,
                   const Skeleton*          skeleton,
                   const std::string&       figureKey,
                   std::optional<uint32_t>  placedAt) {
    const std::string instanceId(textOf(instance, "id"));
    const auto        ref = parseRef(textOf(instance, "url"), duf.name());
    if(!ref)
      return note(std::format("{}: geometry {} names no file", duf.name(), instanceId));
    const auto definition = m_store.resolve(*ref, "geometry_library");
    if(!definition)
      return note(definition.error());
    auto geometry = readGeometry(definition->entry, instanceId);
    if(!geometry)
      return note(geometry.error());
    // a figure's skin, in the file of its geometry, or of the geometry a scene's copy of it is made from
    std::optional<SkinWeights> weights;
    if(skeleton) {
      weights = readSkin(*definition->file, ref->id, geometry->mesh.positions.size());
      if(const auto source = parseRef(textOf(definition->entry, "source"), definition->file->name()); !weights && source)
        if(const auto file = m_store.file(source->file))
          weights = readSkin(**file, source->id, geometry->mesh.positions.size());
      // a strand hair no skin binds goes with the bones its strands' polygon groups name; any other
      // mesh wholly with its root (addSkin's rule for a vertex no bone holds)
      if(!weights) {
        weights = SkinWeights{.ofVertex = std::vector<std::vector<std::pair<uint32_t, float>>>(geometry->mesh.positions.size())};
        const Polylines& strands = geometry->strands;
        if(strands.count() > 0)
          weights->joints = geometry->polygonGroups;
        for(size_t l = 0; l < strands.count(); ++l)
          if(strands.groupOf[l] < geometry->polygonGroups.size())
            for(uint32_t c = strands.start[l]; c < strands.start[l + 1]; ++c)
              weights->ofVertex[strands.points[c]] = {{strands.groupOf[l], 1.0f}};
      }
    }
    // a prop's is placed at its node, its vertices about the node's joint
    const bool rigid = !weights && placedAt && *placedAt < m_rig.bones.size();
    if(rigid)
      for(glm::vec3& p : geometry->mesh.positions)
        p -= m_rig.bones[*placedAt].center;

    // the scene's material for each of its groups, and the UV set the first of them reads by
    std::vector<std::optional<Element>> materialOf(geometry->groups.size());
    std::string                         uvSet;
    std::string                         uvSetFile = duf.name();
    for(const Element material : materials) {
      const auto on = parseRef(textOf(material, "geometry"), duf.name());
      if(!on || on->id != instanceId)
        continue;
      for(const std::string& group : stringsOf(member(material, "groups")))
        if(const auto at = std::ranges::find(geometry->groups, group);
           at != geometry->groups.end() && !materialOf[size_t(at - geometry->groups.begin())])
          materialOf[size_t(at - geometry->groups.begin())] = material;
      if(uvSet.empty())
        uvSet = textOf(material, "uv_set");
    }
    if(uvSet.empty()) {
      uvSet     = textOf(definition->entry, "default_uv_set");
      uvSetFile = definition->file->name();
    }
    std::optional<UvSet> uvs;  // a strand hair's ribbons have their own
    if(const auto uvRef = geometry->strands.count() > 0 ? std::nullopt : parseRef(uvSet, uvSetFile)) {
      if(const auto found = m_store.resolve(*uvRef, "uv_set_library"))
        uvs = readUvSet(found->entry);
      else
        note(found.error());
    }

    // a SubD geometry is drawn refined, its cage (a vertex a position) posed first, its groups'
    // triangles made once it is subdivided beside the others (subdivideAll); the rest as triangles
    // strands likewise, drawn as ribbons once their widths are known (makeRibbons)
    const bool stranded = geometry->strands.count() > 0;
    const bool subdivided = !stranded && m_options.subdivision > 0 && textOf(definition->entry, "type") == kSubdivisionSurface;
    scene::ModelVertices               vertices;
    std::vector<std::vector<uint32_t>> groups(geometry->groups.size());
    std::vector<uint8_t>               drawn(geometry->groups.size(), 0);  // the groups with polygons or strands
    std::vector<uint32_t>              positionOf;                         // each vertex's polygon mesh position
    if(subdivided || stranded) {
      for(size_t p = 0; p < geometry->mesh.polygonCount(); ++p)
        if(const uint32_t g = geometry->mesh.materialOf[p];
           g < drawn.size() && geometry->mesh.polygonStart[p + 1] - geometry->mesh.polygonStart[p] >= kTriangle)
          drawn[g] = 1;
      for(const uint32_t g : geometry->strands.materialOf)
        if(g < drawn.size())
          drawn[g] = 1;
      positionOf.resize(geometry->mesh.positions.size());
      std::iota(positionOf.begin(), positionOf.end(), 0u);
      for(const glm::vec3& p : geometry->mesh.positions)
        vertices.vertices.positions.push_back(p * kMetresPerCentimetre);
    } else {
      TriangleMesh mesh = triangulate(geometry->mesh, uvs ? &*uvs : nullptr, geometry->groups.size(), kMetresPerCentimetre);
      groups            = std::move(mesh.groups);
      positionOf        = std::move(mesh.positionOf);
      vertices.vertices = std::move(mesh.vertices);
      for(size_t g = 0; g < groups.size(); ++g)
        drawn[g] = groups[g].empty() ? 0 : 1;
    }
    if(std::ranges::none_of(drawn, [](uint8_t d) { return d != 0; }))
      return note(std::format("{}: geometry {} has no polygons in its material groups", duf.name(), instanceId));
    const auto set = uint32_t(out.model.vertices.size());
    out.model.vertices.push_back(std::move(vertices));
    // a figure's mesh: the rig's own, which its dials shape, or one that follows it, fitted to its shape
    if(weights) {
      const uint32_t root = placedAt.value_or(m_rigRoot);
      std::vector<uint32_t> strongest = addSkin(*weights, *skeleton, figureKey, root, positionOf, out.model.vertices.back());
      std::string key = std::format("{}#{}", definition->file->name(), ref->id);
      if(skeleton == m_rigSource)
        m_shaped.push_back({.set       = set,
                            .mesh      = geometry->mesh,
                            .uvs       = uvs,
                            .groups    = geometry->groups.size(),
                            .base      = geometry->mesh.positions,
                            .strongest = std::move(strongest),
                            .geometry  = std::move(key)});
      else {
        const std::filesystem::path file(std::u8string(definition->file->name().begin(), definition->file->name().end()));
        const std::u8string folder = (file.parent_path() / kMorphsFolder).generic_u8string();
        m_followers.push_back({.set         = set,
                               .mesh        = geometry->mesh,
                               .uvs         = uvs,
                               .groups      = geometry->groups.size(),
                               .strongest   = std::move(strongest),
                               .rigidity    = readRigidity(definition->entry, geometry->mesh.positions.size()),
                               .morphFolder = std::string(folder.begin(), folder.end()),
                               .geometry    = std::move(key)});
      }
    }
    std::vector<std::optional<uint32_t>> partOf(groups.size());
    for(size_t g = 0; g < groups.size(); ++g) {
      if(!drawn[g])
        continue;
      const uint32_t part         = uint32_t(out.model.parts.size());
      const uint32_t surface      = surfaceFor(duf, materialOf[g], geometry->groups[g], node);
      m_surfaces[surface].strands = stranded;
      out.model.parts.push_back({.vertices = set, .indices = std::move(groups[g]), .material = surface});
      out.model.placements.push_back({.part = part, .node = rigid ? *placedAt + 1 : 0});
      partOf[g] = part;
    }
    if(subdivided)
      m_subdividing.push_back({.set          = set,
                               .mesh         = geometry->mesh,
                               .uvs          = std::move(uvs),
                               .sharpCorners = textOf(definition->entry, "edge_interpolation_mode") == kSharpCorners,
                               .partOf       = std::move(partOf)});
    if(stranded)
      m_stranding.push_back({.set     = set,
                             .strands = std::move(geometry->strands),
                             .partOf  = std::move(partOf),
                             .hair    = hairOf(duf, instanceId, nodeId, geometry->groups)});
  }

  // A group's surface, the material its part draws with once lowered: its definition's channels,
  // then the scene's over them
  uint32_t surfaceFor(const DsonFile& duf, std::optional<Element> instance, const std::string& group, const std::string& node) {
    Surface surface{.item = m_items, .node = node, .group = group};
    if(instance) {
      if(const auto ref = parseRef(textOf(*instance, "url"), duf.name())) {
        if(const auto definition = m_store.resolve(*ref, "material_library")) {
          surface.channels.take(definition->entry, *definition->file);
          surface.shader = shaderOf(definition->entry);
        } else
          note(definition.error());
      }
      surface.channels.take(*instance, duf);
      if(std::string shader = shaderOf(*instance); !shader.empty())
        surface.shader = std::move(shader);
    }
    m_surfaces.push_back(std::move(surface));
    return uint32_t(m_surfaces.size() - 1);
  }

  // An image file from the library, decoded, its levels from `maxSize` down (a layered image's
  // layers are read whole: its compositing scales them)
  std::expected<scene::Image, std::string> readFile(const std::string& path, bool srgb, uint32_t maxSize = io::kFullSize) const {
    const auto file = m_store.library().find(path);
    if(!file)
      return std::unexpected(std::format("{} isn't in the content library", path));
    const core::MappedFile mapped = core::MappedFile::open(*file);
    if(!mapped.ok())
      return std::unexpected(mapped.error());
    io::DecodedImage decoded = io::decodeImage(mapped.bytes(), srgb, maxSize);
    if(!decoded.ok())
      return std::unexpected(std::format("{}: {}", path, decoded.error));
    return std::move(decoded.image);
  }

  // The image a channel reads, its levels from the largest kept down: a file, or a layered image
  // (libraryImage()'s "layered:<file>#<id>") composited
  std::expected<scene::Image, std::string> read(const std::string& path, bool srgb) const {
    if(!path.starts_with(kLayeredImage))
      return readFile(path, srgb, m_options.maxTextureSize);
    const std::string_view where = std::string_view(path).substr(kLayeredImage.size());
    const size_t           hash  = where.rfind('#');
    const auto             file  = m_store.file(std::string(where.substr(0, hash)));
    if(!file)
      return std::unexpected(file.error());
    const auto entry = (*file)->entry(where.substr(hash + 1), "image_library");
    if(!entry)
      return std::unexpected(std::format("{} has no image {}", (*file)->name(), where.substr(hash + 1)));
    return composite(layeredImage(*entry), m_options.maxTextureSize, srgb,
                     [this](const std::string& layer, bool colour) { return readFile(layer, colour); });
  }

  std::expected<scene::Image, std::string> decode(const ImageKey& key) const {
    std::optional<scene::Image> opacity;
    if(!key.opacity.empty()) {
      auto read = this->read(key.opacity, false);
      if(!read)
        return std::unexpected(read.error());
      opacity = std::move(*read);
    }
    if(key.path.empty()) {  // a cut-out alone: white, its grey the alpha
      scene::Image white = *opacity;
      for(std::vector<std::byte>& level : white.levels)
        for(size_t t = 0; t < level.size(); t += kRgba)
          std::fill_n(level.begin() + std::ptrdiff_t(t), kAlpha, kWhite);
      takeAlpha(white, *opacity);
      return white;
    }
    auto image = read(key.path, key.srgb);
    if(image && opacity)
      takeAlpha(*image, *opacity);
    return image;
  }

  AssetStore& m_store;
  LoadOptions m_options;
  // the model's skeleton (a model node a bone, after its root): the first figure's, its bones first, then
  // the bones of what it wears that it hasn't; and each file's own, read once
  Skeleton              m_rig;
  const Skeleton*       m_rigSource = nullptr;  // the first figure's, of m_skeletons
  uint32_t              m_rigRoot   = 0;        // its root's bone
  std::vector<uint32_t> m_itemBones;            // what its items add of their own (a skirt's)
  // the scene's nodes' bones (none for one that has none), and the figure each bone node is of, by the
  // item and the node's id ("0:hip"); each figure's bones, by its node's key and the bone's id
  std::unordered_map<std::string, std::optional<uint32_t>> m_sceneBone;
  std::unordered_map<std::string, std::string>             m_figureOf;
  std::map<std::pair<std::string, std::string>, uint32_t>  m_boneOfFigure;
  std::map<std::string, std::shared_ptr<const Skeleton>>   m_skeletons;
  // its morphs: the folder they're in, the dials the asset's scene sets, those that move its meshes, and
  // the meshes they shape (the first is its body) or fit (what it wears)
  struct Shaped {
    uint32_t                            set = 0;
    PolygonMesh                         mesh;
    std::optional<UvSet>                uvs;
    size_t                              groups = 0;
    std::vector<glm::vec3>              base;         // its positions at rest, unshaped
    std::vector<uint32_t>               strongest;    // each position's strongest bone
    std::string                         geometry;     // its definition's file and id
    std::shared_ptr<scene::Subdivision> subdivision;  // a SubD mesh's refinement, which its HD dials add detail to
  };
  struct Follower {
    uint32_t                set = 0;
    PolygonMesh             mesh;
    std::optional<UvSet>    uvs;
    size_t                  groups = 0;
    std::vector<uint32_t>   strongest;
    std::optional<Rigidity> rigidity;
    std::string             morphFolder;  // where its own copies of the body's dials would be
    std::string             geometry;
  };
  std::string                                     m_morphFolder;
  std::vector<std::pair<std::string, float>>      m_dials;
  std::vector<std::pair<const MorphDial*, float>> m_moving;
  std::vector<Shaped>                             m_shaped;
  std::vector<Follower>                           m_followers;
  // a SubD geometry read and not yet subdivided: its set, its polygons and UVs, and its groups' parts
  struct Subdividing {
    uint32_t                             set = 0;
    PolygonMesh                          mesh;
    std::optional<UvSet>                 uvs;
    bool                                 sharpCorners = false;
    std::vector<std::optional<uint32_t>> partOf;
  };
  std::vector<Subdividing> m_subdividing;
  // a strand hair read and not yet drawn as ribbons: its set, its strands, its groups' parts and the
  // hairs each group grows about its guides
  struct Stranding {
    uint32_t                             set = 0;
    Polylines                            strands;
    std::vector<std::optional<uint32_t>> partOf;
    std::vector<GroupHair>               hair;  ///< each material group's
  };
  std::vector<Stranding>                        m_stranding;
  uint32_t                                      m_items = 0;  // files read
  std::vector<Surface>                          m_surfaces;   // a part's material is its index here
  std::vector<PendingTexture>                   m_textures;
  std::vector<std::pair<uint32_t, EmittedFlux>> m_fluxes;  // the emitters whose light is a flux, by material
  std::map<std::string, size_t>                 m_unlit;   // the lights left out, by why

public:
  /// Notes the lights left out, so many for each reason
  void noteUnlit() {
    for(const auto& [why, count] : m_unlit)
      note(std::format("{} of its lights {} drawn: {}", count, count == 1 ? "isn't" : "aren't", why));
  }
};
}  // namespace

std::expected<LoadedAsset, std::string> loadAsset(AssetStore& store, const AssetRequest& request, const LoadOptions& options) {
  const AssetStore::InUse inUse(store);  // the files it reads shared with loads beside it, then let go
  const std::string&      asset = request.asset;
  Builder                 builder(store, options);
  // each step's time, ended as the next begins
  auto       stepped = std::chrono::steady_clock::now();
  const auto step    = [&](double LoadedAsset::Steps::* into) {
    const auto now = std::chrono::steady_clock::now();
    builder.out.steps.*into += std::chrono::duration<double, std::milli>(now - stepped).count();
    stepped = now;
  };
  builder.out.model.name = std::filesystem::path(std::u8string(asset.begin(), asset.end())).stem().string();
  builder.out.model.nodes.push_back({.name = builder.out.model.name});
  std::vector<std::string> dufs = {asset};
  for(const WornItem& worn : request.worn)
    if(!std::ranges::contains(dufs, worn.asset))
      dufs.push_back(worn.asset);
  builder.readAhead(dufs);
  if(std::string error = builder.addDuf(asset); !error.empty())
    return std::unexpected(std::move(error));
  // a file of several items (an outfit, a hair and its parts) is listed once an item: it is read once
  std::map<std::string, uint32_t> itemOf = {{pathKey(asset), 0}};
  for(const WornItem& worn : request.worn) {
    const std::string key = pathKey(worn.asset);
    if(itemOf.contains(key))
      continue;
    const uint32_t item = builder.items();
    if(std::string error = builder.addDuf(worn.asset); !error.empty())
      builder.out.notes.push_back(std::move(error));
    else
      itemOf.emplace(key, item);
  }

  // what the character's script puts on its add-ons: a brow style's own materials, then its own
  for(uint32_t item = 1; item < builder.items(); ++item)
    for(const std::string_view brows : {kCardBrows, kFiberBrows})
      if(builder.hasNode(item, brows))
        builder.addPreset(std::format("{}{} MAT.duf", kBrowMaterials, brows == kCardBrows ? "Card Eyebrows" : "Fiber Eyebrows"), item);
  if(const auto duf = store.file(asset))
    for(const Addon& addon : addonsOf(**duf))
      if(const auto worn = itemOf.find(pathKey(addon.file)); worn != itemOf.end())
        for(const std::string& preset : addon.presets)
          builder.addPreset(preset, worn->second);
  // each item's colour, once however often its file is listed
  std::vector<std::pair<uint32_t, std::string>> colored;
  for(const WornItem& worn : request.worn)
    if(const auto item = itemOf.find(pathKey(worn.asset)); item != itemOf.end() && !worn.color.empty()) {
      if(std::ranges::contains(colored, std::pair(item->second, worn.color)))
        continue;
      colored.emplace_back(item->second, worn.color);
      builder.addPreset(worn.color, item->second);
    }
  for(const std::string& preset : request.presets)
    builder.addPreset(preset, 0);
  step(&LoadedAsset::Steps::read);
  core::throwIfStopped(options.stop);

  // its materials, and the images they read decoded beside the rest, which reads none of them
  builder.lowerSurfaces();
  // the thread its decoding starts from works at the import's priority, so its images always move on;
  // what it throws (a stop) is thrown here once it is joined
  std::vector<Builder::DecodedImage> images;
  double                             decodedIn   = 0.0;
  const auto                         decodedFrom = std::chrono::steady_clock::now();
  std::exception_ptr                 decodeError;
  std::jthread                       decoding([&] {
    core::lowerThisThreadsPriority();
    try {
      images = builder.decodeImages();
    } catch(...) {
      decodeError = std::current_exception();
    }
    decodedIn = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - decodedFrom).count();
  });
  builder.subdivideAll();
  builder.makeRibbons();
  step(&LoadedAsset::Steps::drawn);
  core::throwIfStopped(options.stop);
  builder.shapeAndPose(request);
  builder.spreadFluxes();
  step(&LoadedAsset::Steps::shaped);
  decoding.join();
  if(decodeError)
    std::rethrow_exception(decodeError);
  step(&LoadedAsset::Steps::waited);
  builder.takeImages(std::move(images));
  builder.out.steps.images = decodedIn;
  builder.noteUnlit();
  if(std::string problem = builder.out.model.firstProblem(); !problem.empty())
    return std::unexpected(std::format("{}: {}", asset, problem));
  return std::move(builder.out);
}

}  // namespace fv::daz
