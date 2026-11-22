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
#include "engine/daz/pose.hpp"
#include "engine/daz/preset.hpp"
#include "engine/daz/restyle.hpp"
#include "engine/daz/shape_preset.hpp"
#include "engine/daz/subdivide.hpp"
#include "engine/daz/surfaces.hpp"
#include "engine/daz/wardrobe.hpp"
#include "engine/io/ies_profile.hpp"
#include "engine/io/image_decode.hpp"
#include "engine/scene/color.hpp"
#include "engine/scene/strands.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <glm/gtc/matrix_transform.hpp>

#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <map>
#include <numeric>
#include <optional>
#include <regex>
#include <unordered_map>
#include <set>
#include <span>
#include <thread>

namespace fv::daz {

namespace {
// DSON's lengths are centimetres; the scene's are metres
constexpr float kMetresPerCentimetre = 0.01f;
// a set of a vertex's influences: glTF's JOINTS_n and WEIGHTS_n hold four
constexpr size_t kInfluencesASet = 4;
// where a figure's morphs are, beside its .dsf
constexpr std::string_view kMorphsFolder = "Morphs";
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
// a mesh that follows the figure but is of no item of it (a figure of the asset's own beside it)
constexpr uint32_t kNoItem = std::numeric_limits<uint32_t>::max();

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

// The number of the file a worn item's key names ("w3.2": 3); 0 for none
int numberOfKey(std::string_view key) {
  int number = 0;
  if(key.size() > 1 && key[0] == 'w')
    std::from_chars(key.data() + 1, key.data() + key.size(), number);
  return number;
}
// The key of a file's `piece`, its first's being `base` ("w3": "w3", "w3.1", ...)
std::string keyOfPiece(const std::string& base, uint32_t piece) {
  return piece == 0 ? base : std::format("{}.{}", base, piece);
}

// An add-on a character's post-load script loads (Genesis 9's eyes), and the material presets it puts
// on it, as library paths
struct Addon {
  std::string              name;  // its node's name (Genesis9Eyes): a figure that has one isn't given another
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
      Addon addon{.name = std::string(textOf(*value, "AssetName")), .file = libraryPathOf(textOf(*value, "AssetFile"))};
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

// Where a material's texture reads an image yet to be decoded
struct PendingTexture {
  uint32_t             material = 0;
  LoweredSurface::Slot slot     = LoweredSurface::Slot::BaseColor;
  ImageKey             key;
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
  /// gives them; of a file put on the figure, only the pieces `only` lists, where it lists them (each
  /// of its nodes that hangs from none of its others is a piece, in the order they are placed)
  std::string addDuf(const std::string& file, std::optional<std::set<uint32_t>> only = std::nullopt) {
    m_onlyPieces   = std::move(only);
    m_pieces       = 0;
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
    // the dials the asset's scene sets (a character's shape; an item's style), by the id their files
    // give them
    simdjson::dom::array                       modifiers;
    std::vector<std::pair<std::string, float>> dials;
    if(const auto held = member(*scene, "modifiers"); held && held->get_array().get(modifiers) == simdjson::SUCCESS)
      for(const Element modifier : modifiers)
        if(const auto channel = member(modifier, "channel")) {
          const std::string_view url = textOf(modifier, "url");
          dials.emplace_back(decodeUri(url.substr(url.find('#') + 1)),
                             float(numberOf(*channel, "current_value", numberOf(*channel, "value"))));
        }
    if(m_items == 0)
      m_dials = dials;
    // its nodes by id, so each is placed after its parent
    std::unordered_map<std::string, Element> byId;
    for(const Element node : nodes)
      byId.try_emplace(std::string(textOf(node, "id")), node);
    const size_t itemsBefore = m_worn.size();
    for(const Element node : nodes)
      placeNode(**duf, node, byId, materials);
    for(size_t i = itemsBefore; i < m_worn.size(); ++i)
      m_worn[i].own = dials;
    m_fileOf.push_back(file);
    ++m_items;
    return {};
  }

  /// Reads what is put on `figure` from here on, as a load reads what a figure wears: its rig, its root
  /// and its Morphs folder the figure's, `filesRead` files read before (each file now an item's), and
  /// its model's nodes as they stand, after which the bones an item brings of its own are added.
  /// The model it builds holds only what is put on, its nodes but the figure's (wearItems merges it).
  void wearOn(const EditableFigure& figure, const scene::Model& model, uint32_t filesRead) {
    m_rig         = figure.rig();
    m_rigSource   = &m_wearer;
    m_rigRoot     = figure.parts().root;
    m_morphFolder = figure.parts().morphFolder;
    m_items       = filesRead;
    m_fileOf.assign(filesRead, std::string());
    out.model.name  = model.name;
    out.model.nodes = model.nodes;
  }
  /// What a wear read (wearOn): the meshes that follow the figure, the bones its items brought of their
  /// own, and the rig with them
  std::vector<EditableFigure::WornMesh> takeFollowers() {
    std::vector<EditableFigure::WornMesh> worn;
    for(Follower& follower : m_followers)
      worn.push_back(wornOf(std::move(follower)));
    m_followers.clear();
    return worn;
  }
  const Skeleton&              rig() const { return m_rig; }
  const std::vector<uint32_t>& itemBones() const { return m_itemBones; }
  const std::vector<double>&   areas() const { return m_areas; }

  /// Its worn items finished: those that came to nothing (no geometry, no light) left out, the rest
  /// each with the library path of the file it came from (none for the asset's own) and a key: the
  /// request's for its piece of its file, else its node's id (of the asset's own), else the next
  /// "w<n>" (".<k>" after it for a file's k-th piece) of none in `taken` (what the figure wears
  /// already) or the request; and each of their surfaces knowing its item's key
  void finishItems(std::span<const WornItem> request, std::vector<std::string> taken, int64_t lastId = 0) {
    int wears = 0;  // the last file's number a key has
    for(const WornItem& asked : request) {
      wears  = std::max(wears, numberOfKey(asked.key));
      lastId = std::max(lastId, asked.id);
    }
    for(const std::string& key : taken)
      wears = std::max(wears, numberOfKey(key));
    std::vector<uint32_t>             kept(m_worn.size(), kNoItem);
    std::vector<EditableFigure::Item> items;
    std::map<uint32_t, std::string>   baseOf;  // each file's key
    for(size_t i = 0; i < m_worn.size(); ++i) {
      EditableFigure::Item& item = m_worn[i];
      if(item.sets.empty() && item.lights.empty())
        continue;
      const uint32_t piece = m_pieceOf[i];
      if(item.file > 0) {
        item.asset = m_fileOf[item.file];
        std::string key;
        // the request's: its key for this piece, else (a file from before keys) its number by its label
        for(const WornItem& asked : request)
          if(pathKey(asked.asset) == pathKey(item.asset)
             && (asked.key.empty() ? asked.label == item.label : uint32_t(pieceOfKey(asked.key)) == piece)) {
            key     = asked.key;
            item.id = asked.id;
          }
        if(key.empty() || std::ranges::contains(taken, key)) {
          auto base = baseOf.find(item.file);
          if(base == baseOf.end() || std::ranges::contains(taken, keyOfPiece(base->second, piece)))
            base = baseOf.insert_or_assign(item.file, std::format("w{}", ++wears)).first;
          key = keyOfPiece(base->second, piece);
        } else
          baseOf.try_emplace(item.file, key.substr(0, key.find('.')));
        item.key = std::move(key);
      } else
        // the asset's own: by its node's id, as the old app named them, once
        for(int again = 1; std::ranges::contains(taken, item.key); ++again)
          item.key = std::format("{}.{}", m_worn[i].node, again);
      taken.push_back(item.key);
      if(item.id <= 0)
        item.id = ++lastId;
      for(const uint32_t surface : item.materials)
        m_surfaces[surface].worn = item.key;
      kept[i] = uint32_t(items.size());
      items.push_back(std::move(item));
    }
    m_worn = std::move(items);
    for(Follower& follower : m_followers)
      follower.owner = follower.owner < kept.size() ? kept[follower.owner] : kNoItem;
  }

  /// Its shape and pose, through the figure kept to be shaped again (EditableFigure): the files'
  /// dials and bones' channels, the request's over them, then the formulas; what it wears fitted to
  /// that shape. A figure's (the asset's first's) is kept with what it made.
  void shapeAndPose(const AssetRequest& request) {
    if(m_rig.bones.empty())
      return;
    EditableFigure::Parts parts{.rig         = m_rig,
                                .root        = m_rigRoot,
                                .itemBones   = m_itemBones,
                                .morphFolder = m_morphFolder,
                                .own         = m_dials,
                                .bodySkin    = std::move(m_bodySkin)};
    for(Shaped& shaped : m_shaped)
      parts.meshes.push_back({.set       = shaped.set,
                              .mesh      = std::make_shared<const PolygonMesh>(std::move(shaped.mesh)),
                              .uvs       = shaped.uvs ? std::make_shared<const UvSet>(std::move(*shaped.uvs)) : nullptr,
                              .groups    = shaped.groups,
                              .strongest = std::move(shaped.strongest),
                              .geometry  = std::move(shaped.geometry),
                              .subdivision = std::move(shaped.subdivision)});
    for(Follower& follower : m_followers)
      parts.worn.push_back(wornOf(std::move(follower)));
    parts.items = m_worn;
    m_shaped.clear();
    m_followers.clear();
    const auto figure = std::make_shared<const EditableFigure>(m_store, std::move(parts));
    // the request's dials, the last of a name over the others, each as a scene file names it
    ShapeValues values{.pose = request.pose};
    for(const auto& [name, value] : request.morphs)
      values.dials[name] = value;
    if(std::vector<std::string> unknown = figure->named(values.dials); !unknown.empty()) {
      note(std::format("its morphs {} aren't in its Morphs folder", unknown.front())
           + (unknown.size() > 1 ? std::format(" and {} more", unknown.size() - 1) : ""));
      out.unknownDials = std::move(unknown);
    }
    Reshaped shaped = figure->reshape(m_store, values, out.model, nullptr, m_options.stop);
    out.model       = std::move(shaped.model);
    out.pose        = std::move(shaped.pose);
    out.shapedBy    = shaped.shapedBy;
    out.fitted      = shaped.fitted;
    out.detailedBy  = shaped.detailedBy;
    for(std::string& text : shaped.notes)
      note(std::move(text));
    if(m_rigSource) {
      out.figure = figure;
      out.shape  = std::move(shaped.shape);
    }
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
      // each group's strands' triangles in the order of their level of detail (scene::lodPlace), so a
      // share of the hair is the head of each part's triangles: what the renderer draws while it moves
      for(size_t g = 0; g < s.partOf.size(); ++g)
        if(s.partOf[g]) {
          std::vector<size_t> ordered;
          for(size_t l = 0; l < strands->strandCount(); ++l)
            if(materialOf[l] == g)
              ordered.push_back(l);
          scene::sortByLod(ordered);
          std::vector<uint32_t>& triangles = out.model.parts[*s.partOf[g]].indices.edit();
          for(const size_t l : ordered)
            strands->appendTriangles(l, triangles);
        }
      strands->lodOrdered = true;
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
  /// What the files put on the figure, once finished (finishItems)
  const std::vector<EditableFigure::Item>& wornItems() const { return m_worn; }
  /// The library path of the file read as `item` (Surface::item); empty for one read before a wear
  const std::string& fileOf(uint32_t item) const {
    static const std::string none;
    return item < m_fileOf.size() ? m_fileOf[item] : none;
  }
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

  /// Each surface's channels as the material the renderer draws (lowerSurface), and the images it reads;
  /// an emitter whose light is a flux has it spread over its parts' area once they are shaped
  /// (spreadFluxes). Before them, the surfaces as the asset came with its own presets, which its
  /// materials are made again from (MaterialSource, restyle), and what each is a surface of.
  void lowerSurfaces(std::vector<Surface> base, std::span<const scene::MaterialEdits> edits = {}) {
    m_base             = std::move(base);
    out.model.surfaces = factsOf(m_surfaces);
    for(size_t s = 0; s < m_surfaces.size(); ++s) {
      LoweredSurface lowered = lowerSurface(m_surfaces[s]);
      if(s < edits.size())
        tintSurface(lowered, edits[s]);  // a scene file's tint, baked as it is decoded
      const auto index = uint32_t(out.model.materials.size());
      out.model.materials.push_back(lowered.material);
      describeMaps(out.model.surfaces[s], lowered);
      if(lowered.hairGradient) {
        scene::Material& material = out.model.materials.back();
        material.baseColor        = glm::vec4(1.0f, 1.0f, 1.0f, material.baseColor.w);
        material.baseColorTexture = hairTexture(uint32_t(out.model.images.size()));
        out.model.images.push_back(std::make_shared<const scene::Image>(hairImage(*lowered.hairGradient, lowered.tint)));
      }
      for(auto& [slot, key] : lowered.textures)
        m_textures.push_back({.material = index, .slot = slot, .key = std::move(key)});
      if(lowered.flux)
        m_fluxes.emplace_back(index, *lowered.flux);
    }
  }

  /// Each emitter whose light is a flux (lowerSurfaces) given it spread over its parts' area, as
  /// subdivided and shaped
  void spreadFluxes() {
    m_areas.assign(out.model.materials.size(), 0.0);
    for(const auto& [index, flux] : m_fluxes) {
      scene::Material& material = out.model.materials[index];
      m_areas[index]            = areaOf(index);
      spreadFlux(material, flux, m_areas[index]);
    }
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
  /// Those held already (holdImages) aren't.
  std::vector<DecodedImage> decodeImages() const {
    std::vector<DecodedImage> images;
    for(const PendingTexture& texture : m_textures)
      if(!m_held.contains(texture.key)
         && std::ranges::none_of(images, [&](const DecodedImage& d) { return d.key == texture.key; }))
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
          images[order[i]].image = m_reader.decode(images[order[i]].key);
        },
        core::Urgency::Late);
    return images;
  }

  /// The images the materials read that `source` holds decoded already (a figure's something is put
  /// on): decodeImages leaves them, and takeImages takes them as they are
  void holdImages(const MaterialSource& source) {
    for(const PendingTexture& texture : m_textures)
      if(auto image = source.image(texture.key))
        m_held.emplace(texture.key, std::move(image));
  }

  /// Adds the images decodeImages() decoded to the model, and points the materials' textures at them;
  /// what its materials are made again from keeps them too (MaterialSource)
  void takeImages(std::vector<DecodedImage> decoded) {
    auto source = std::make_shared<MaterialSource>(std::move(m_base), std::move(m_areas), m_options.maxTextureSize);
    std::map<ImageKey, uint32_t> slot;
    for(const auto& [key, image] : m_held) {
      slot.emplace(key, uint32_t(out.model.images.size()));
      out.model.images.push_back(image);
      source->keep(key, image);
    }
    for(DecodedImage& d : decoded) {
      if(!d.image) {
        out.notes.push_back(d.image.error());
        continue;
      }
      slot.emplace(d.key, uint32_t(out.model.images.size()));
      out.model.images.push_back(std::make_shared<const scene::Image>(std::move(*d.image)));
      source->keep(d.key, out.model.images.back());
    }
    for(const PendingTexture& texture : m_textures) {
      const auto found = slot.find(texture.key);
      textureOf(out.model.materials[texture.material], texture.slot).image =
          found == slot.end() ? std::nullopt : std::optional<uint32_t>(found->second);
    }
    out.materials = std::move(source);
  }

  /// The surfaces as they stand: the asset's and what it wears, with the presets put on so far
  const std::vector<Surface>& surfaces() const { return m_surfaces; }
  std::vector<Surface>&       surfaces() { return m_surfaces; }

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
    const std::string      label(textOf(node, "label", name));  // as DAZ Studio's Scene pane names it

    // the worn item it is of: its parent's; a node of a file put on the figure that hangs from none of
    // that file's (or one of the figure's own file that conforms to it) is an item of its own
    std::optional<uint32_t> item;
    if(m_skipped.contains(parentKey))
      return skip(key);  // of a piece not put on
    if(const auto parentItem = m_itemOfNode.find(parentKey); !parentKey.empty() && parentItem != m_itemOfNode.end())
      item = parentItem->second;
    else if(m_items > 0 || member(node, "conform_target")) {
      // the file's next piece, unless the request leaves it off (a hair's cap taken off before)
      const uint32_t piece = m_pieces++;
      if(m_items > 0 && m_onlyPieces && !m_onlyPieces->contains(piece))
        return skip(key);
      m_worn.push_back({.label = label, .node = name, .key = id, .file = m_items});
      m_pieceOf.push_back(piece);
      item = uint32_t(m_worn.size() - 1);
    }
    if(item) {
      m_itemOfNode[key] = *item;
      if(definition && type != kBoneType)
        m_worn[*item].sources.push_back(std::format("{}#{}", definition->file->name(), ref->id));
    }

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
        if(auto light = readLight(sources, [this](std::string_view file) { return lightProfile(file); })) {
          if(item)
            m_worn[*item].lights.push_back(uint32_t(out.model.lights.size()));
          out.model.lights.push_back({.light = *light, .node = *bone + 1});
        } else
          ++m_unlit[light.error()];
      }
    }
    if(!figureKey.empty())
      m_figureOf[key] = figureKey;
    m_sceneBone[key] = bone;

    simdjson::dom::array geometries;
    if(const auto held = member(node, "geometries"); held && held->get_array().get(geometries) == simdjson::SUCCESS)
      for(const Element geometry : geometries)
        addGeometry(duf, geometry, materials, id, name, label, skeleton.get(), figureKey, bone, item);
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

  // A figure's skin's weights by the rig's bones, a list a position: its body's, which its body
  // sliders are made from
  std::vector<std::vector<std::pair<uint32_t, float>>> skinByBone(const SkinWeights& weights, const std::string& figureKey) const {
    std::vector<std::optional<uint32_t>> rigBone;
    for(const std::string& id : weights.joints) {
      const auto mine = m_boneOfFigure.find({figureKey, id});
      rigBone.push_back(mine != m_boneOfFigure.end() ? std::optional(mine->second) : m_rig.find(id));
    }
    std::vector<std::vector<std::pair<uint32_t, float>>> skin(weights.ofVertex.size());
    for(size_t p = 0; p < skin.size(); ++p)
      for(const auto& [j, weight] : weights.ofVertex[p])
        if(rigBone[j])
          skin[p].emplace_back(*rigBone[j], weight);
    return skin;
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
                   const std::string&       label,
                   const Skeleton*          skeleton,
                   const std::string&       figureKey,
                   std::optional<uint32_t>  placedAt,
                   std::optional<uint32_t>  item) {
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
    if(item)
      m_worn[*item].sets.push_back(set);
    // a figure's mesh: the rig's own, which its dials shape, or one that follows it, fitted to its shape
    if(weights) {
      const uint32_t root = placedAt.value_or(m_rigRoot);
      std::vector<uint32_t> strongest = addSkin(*weights, *skeleton, figureKey, root, positionOf, out.model.vertices.back());
      if(item)
        m_worn[*item].skins.push_back(*out.model.vertices.back().skin);
      std::string key = std::format("{}#{}", definition->file->name(), ref->id);
      if(skeleton == m_rigSource) {
        // the body's skin, by rig bone: what its body sliders are made from
        if(m_shaped.empty())
          m_bodySkin = skinByBone(*weights, figureKey);
        m_shaped.push_back({.set       = set,
                            .mesh      = geometry->mesh,
                            .uvs       = uvs,
                            .groups    = geometry->groups.size(),
                            .strongest = std::move(strongest),
                            .geometry  = std::move(key)});
      } else {
        const std::filesystem::path file(std::u8string(definition->file->name().begin(), definition->file->name().end()));
        const std::u8string folder = (file.parent_path() / kMorphsFolder).generic_u8string();
        m_followers.push_back({.set         = set,
                               .mesh        = geometry->mesh,
                               .uvs         = uvs,
                               .groups      = geometry->groups.size(),
                               .strongest   = std::move(strongest),
                               .rigidity    = readRigidity(definition->entry, geometry->mesh.positions.size()),
                               .morphFolder = std::string(folder.begin(), folder.end()),
                               .geometry    = std::move(key),
                               .item        = label,
                               .owner       = item.value_or(kNoItem)});
      }
    }
    std::vector<std::optional<uint32_t>> partOf(groups.size());
    for(size_t g = 0; g < groups.size(); ++g) {
      if(!drawn[g])
        continue;
      const uint32_t part         = uint32_t(out.model.parts.size());
      const uint32_t surface      = surfaceFor(duf, materialOf[g], geometry->groups[g], node);
      m_surfaces[surface].strands = stranded;
      if(item) {
        m_worn[*item].parts.push_back(part);
        m_worn[*item].materials.push_back(surface);
      }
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

  AssetStore& m_store;
  LoadOptions m_options;
  ImageReader m_reader{m_store, m_options.maxTextureSize};
  // the model's skeleton (a model node a bone, after its root): the first figure's, its bones first, then
  // the bones of what it wears that it hasn't; and each file's own, read once
  Skeleton              m_rig;
  const Skeleton*       m_rigSource = nullptr;  // the first figure's, of m_skeletons; m_wearer's in a wear
  Skeleton              m_wearer;               // what m_rigSource is while putting things on a figure
  uint32_t              m_rigRoot = 0;          // its root's bone
  std::vector<uint32_t> m_itemBones;            // what its items add of their own (a skirt's)
  // the scene's nodes' bones (none for one that has none), and the figure each bone node is of, by the
  // item and the node's id ("0:hip"); each figure's bones, by its node's key and the bone's id
  std::unordered_map<std::string, std::optional<uint32_t>> m_sceneBone;
  std::unordered_map<std::string, std::string>             m_figureOf;
  std::map<std::pair<std::string, std::string>, uint32_t>  m_boneOfFigure;
  std::map<std::string, std::shared_ptr<const Skeleton>>   m_skeletons;
  // its morphs: the folder they're in, the dials the asset's scene sets, and the meshes they shape (the
  // first is its body, its skin by rig bone kept) or fit (what it wears): the editable figure's parts
  struct Shaped {
    uint32_t              set = 0;
    PolygonMesh           mesh;
    std::optional<UvSet>  uvs;
    size_t                groups = 0;
    std::vector<uint32_t> strongest;                        // each position's strongest bone
    std::string           geometry;                         // its definition's file and id
    std::shared_ptr<const scene::Subdivision> subdivision;  // a SubD mesh's refinement, which its HD dials add detail to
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
    std::string             item;             // its node's label ("Genesis 9 Eyes"), else its name
    uint32_t                owner = kNoItem;  // its worn item (m_worn)
  };
  // A follower as a figure keeps it: what is never changed once read shared by every figure that wears it
  static EditableFigure::WornMesh wornOf(Follower&& follower) {
    return {.set       = follower.set,
            .mesh      = std::make_shared<const PolygonMesh>(std::move(follower.mesh)),
            .uvs       = follower.uvs ? std::make_shared<const UvSet>(std::move(*follower.uvs)) : nullptr,
            .groups    = follower.groups,
            .strongest = std::move(follower.strongest),
            .rigidity  = follower.rigidity ? std::make_shared<const Rigidity>(std::move(*follower.rigidity)) : nullptr,
            .morphFolder = std::move(follower.morphFolder),
            .geometry    = std::move(follower.geometry),
            .item        = std::move(follower.item),
            .owner       = follower.owner};
  }
  // what it wears, each node of a file put on it that hangs from none of that file's, and what of the
  // model is its; and the item each placed node is of, by its key
  std::vector<EditableFigure::Item>         m_worn;
  std::vector<uint32_t>                     m_pieceOf;  // each item's place among its file's pieces
  std::unordered_map<std::string, uint32_t> m_itemOfNode;
  std::vector<std::string>                  m_fileOf;  // each file read's library path, in order
  // the pieces of the file being read: how many so far, and those put on (none: all of them); the
  // nodes of those left off, by key
  uint32_t                          m_pieces = 0;
  std::optional<std::set<uint32_t>> m_onlyPieces;
  std::set<std::string>             m_skipped;

  // A node of a piece not put on, left out with every node under it
  std::optional<uint32_t> skip(const std::string& key) {
    m_skipped.insert(key);
    m_sceneBone[key] = std::nullopt;
    return std::nullopt;
  }
  std::string                                          m_morphFolder;
  std::vector<std::pair<std::string, float>>           m_dials;
  std::vector<Shaped>                                  m_shaped;
  std::vector<Follower>                                m_followers;
  std::vector<std::vector<std::pair<uint32_t, float>>> m_bodySkin;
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
  std::vector<Stranding>                                  m_stranding;
  uint32_t                                                m_items = 0;  // files read
  std::vector<Surface>                                    m_surfaces;   // a part's material is its index here
  std::vector<PendingTexture>                             m_textures;
  std::map<ImageKey, std::shared_ptr<const scene::Image>> m_held;    // decoded before, by holdImages
  std::vector<std::pair<uint32_t, EmittedFlux>>           m_fluxes;  // the emitters whose light is a flux, by material
  std::vector<Surface>          m_base;   // the surfaces as the asset came, before the request's presets
  std::vector<double>           m_areas;  // each material's area at rest, its flux's (0 for the rest)
  std::map<std::string, size_t> m_unlit;  // the lights left out, by why

  // The photometric web at library path `file` (a light's Light Profile), read once for the store; none
  // where it can't be, which the notes say (its light then shines evenly)
  std::shared_ptr<const scene::LightProfile> lightProfile(std::string_view file) {
    std::string error;
    auto        profile = m_store.remember<scene::LightProfile>(std::format("light profile:{}", file), [&] {
      const auto path = m_store.library().find(file);
      if(!path) {
        error = "isn't in the content library";
        return std::shared_ptr<const scene::LightProfile>();
      }
      auto read = io::readIesProfile(*path);
      if(!read) {
        error = read.error();
        return std::shared_ptr<const scene::LightProfile>();
      }
      return std::make_shared<const scene::LightProfile>(std::move(*read));
    });
    if(!error.empty())
      note(std::format("the light profile {} {}: its light shines evenly", file, error));
    return profile;
  }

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
  // a file of several items (an outfit, a hair and its parts) is listed once an item: it is read once,
  // and where each of its items has a key, those pieces of it alone are put on (one taken off stays off)
  std::map<std::string, uint32_t> itemOf = {{pathKey(asset), 0}};
  for(const WornItem& worn : request.worn) {
    const std::string key = pathKey(worn.asset);
    if(itemOf.contains(key))
      continue;
    std::optional<std::set<uint32_t>> pieces = std::set<uint32_t>();
    for(const WornItem& same : request.worn)
      if(pathKey(same.asset) == key) {
        if(same.key.empty())
          pieces.reset();
        if(pieces)
          pieces->insert(uint32_t(pieceOfKey(same.key)));
      }
    const uint32_t item = builder.items();
    if(std::string error = builder.addDuf(worn.asset, std::move(pieces)); !error.empty())
      builder.out.notes.push_back(std::move(error));
    else
      itemOf.emplace(key, item);
  }
  // what its character's post-load script puts on it (Character Addon Loader.dse: Genesis 9's eyes, mouth,
  // tear, lashes and brows), each an item of its own, as DAZ Studio and the old app put them on; one whose
  // file it wears already, or whose node it has already (its scene's own, another product's eyes), isn't
  std::vector<Addon> addons;
  if(const auto duf = store.file(asset))
    addons = addonsOf(**duf);
  std::vector<std::string> addonFiles;
  for(const Addon& addon : addons)
    if(!itemOf.contains(pathKey(addon.file)) && !std::ranges::contains(addonFiles, pathKey(addon.file), pathKey)
       && (addon.name.empty() || !std::ranges::contains(builder.surfaces(), addon.name, &Surface::node)))
      addonFiles.push_back(addon.file);
  builder.readAhead(addonFiles);
  for(const std::string& file : addonFiles) {
    const uint32_t item = builder.items();
    if(std::string error = builder.addDuf(file); !error.empty())
      builder.out.notes.push_back(std::move(error));
    else
      itemOf.emplace(pathKey(file), item);
  }
  builder.finishItems(request.worn, {});

  // what the character's script puts on its add-ons: a brow style's own materials, then its own
  for(uint32_t item = 1; item < builder.items(); ++item)
    for(const std::string_view brows : {kCardBrows, kFiberBrows})
      if(builder.hasNode(item, brows))
        builder.addPreset(std::format("{}{} MAT.duf", kBrowMaterials, brows == kCardBrows ? "Card Eyebrows" : "Fiber Eyebrows"), item);
  for(const Addon& addon : addons)
    if(const auto worn = itemOf.find(pathKey(addon.file)); worn != itemOf.end())
      for(const std::string& preset : addon.presets)
        builder.addPreset(preset, worn->second);
  // as it came, which its materials are made again from; then the scene's presets and choices over it
  std::vector<Surface> base = builder.surfaces();
  for(const std::string& preset : request.presets)
    builder.addPreset(preset, 0);
  // each item's colour, a choice of its item's (by its key, by its piece's label where it has none, else
  // each item of its file), once
  scene::MaterialChoices choices = request.choices;
  for(const WornItem& worn : request.worn)
    for(const EditableFigure::Item& item : builder.wornItems())
      if(!worn.color.empty()
         && (worn.key.empty() ? pathKey(item.asset) == pathKey(worn.asset) && (worn.label.empty() || worn.label == item.label) :
                                item.key == worn.key)
         && !std::ranges::contains(choices.colors, item.key, &std::pair<std::string, std::string>::first)) {
        choices.colors.emplace_back(item.key, worn.color);
        builder.out.colors.emplace_back(item.key, worn.color);
      }
  std::vector<scene::MaterialEdits> edits;  // the maps a scene file's edits swap, by material
  if(!request.edits.empty()) {
    const std::vector<std::string> keys = surfaceKeys(builder.surfaces());
    edits.resize(keys.size());
    for(const auto& [key, edited] : request.edits)
      if(const auto at = std::ranges::find(keys, key); at != keys.end())
        edits[size_t(at - keys.begin())] = edited;
  }
  std::vector<std::string> setBy;  // each surface's preset that set it last, for the Material tab
  for(std::string& note : applyChoices(store, builder.surfaces(), choices, edits, &setBy))
    builder.out.notes.push_back(std::move(note));
  step(&LoadedAsset::Steps::read);
  core::throwIfStopped(options.stop);

  // its materials, and the images they read decoded beside the rest, which reads none of them
  builder.lowerSurfaces(std::move(base), edits);
  for(size_t s = 0; s < setBy.size() && s < builder.out.model.surfaces.size(); ++s)
    builder.out.model.surfaces[s].preset = std::move(setBy[s]);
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
  builder.out.materials->unheard(builder.out.notes);  // said by the load: a restyle doesn't tell them again
  builder.out.steps.images = decodedIn;
  builder.noteUnlit();
  if(std::string problem = builder.out.model.firstProblem(); !problem.empty())
    return std::unexpected(std::format("{}: {}", asset, problem));
  return std::move(builder.out);
}

}  // namespace fv::daz

namespace fv::daz {

namespace {
// A heel's file poses the feet: its foot and toe bones' channels, or the figure's foot dials
// (body_ctrl_lFootHeeledShoe), as the old app's footChannels told them apart; a degree's half and a
// dial's hundredth are what a file writes at rest, not a pose
constexpr float kRestTurn = 0.5f;
constexpr float kRestDial = 0.01f;
bool            footish(std::string_view name) {
  static const std::regex foot("foot|toe|heel|metatarsal", std::regex::ECMAScript | std::regex::icase | std::regex::optimize);
  return std::regex_search(name.begin(), name.end(), foot);
}

// Where `values` turn bone `id` (or of name `name`) about `axis`; none: as its files stand it
std::optional<float> turnOf(const ShapeValues& values, const std::string& id, const std::string& name, int axis) {
  for(const PoseValue& value : values.pose)
    if((value.bone == id || value.bone == name) && value.motion == Motion::Rotation && value.axis == axis)
      return value.value;
  return std::nullopt;
}

// The feet `file` (a heel's) poses on `figure`, put into `values` (DAZ Studio applies a wearable's scene
// animations to the figure it goes on), each with what it was: its foot dials the figure has, its foot
// bones' turns held to their limits (the old app's commitWear, for a heel made for this figure: its
// channels axis by axis). None when it poses nothing (every value at rest).
std::vector<EditableFigure::FootSet> footPoseOf(AssetStore& store, const std::string& file, const EditableFigure& figure, ShapeValues& values) {
  std::vector<EditableFigure::FootSet> out;
  const auto                           preset = readShapePreset(store, file);
  if(!preset)
    return out;
  std::vector<std::pair<std::string, float>> dials;
  std::vector<PoseValue>                     turns;
  bool                                       poses = false;
  for(const auto& [modifier, value] : preset->dials)
    if(footish(modifier)) {
      dials.emplace_back(modifier, value);
      poses = poses || std::abs(value) > kRestDial;
    }
  for(const PoseValue& value : preset->pose)
    if(value.motion == Motion::Rotation && value.axis >= 0 && value.axis < kGeneralAxis && footish(value.bone)) {
      turns.push_back(value);
      poses = poses || std::abs(value.value) > kRestTurn;
    }
  if(!poses)
    return out;
  for(const auto& [modifier, value] : dials) {
    const std::string name = figure.nameOf(modifier);
    if(name.empty())
      continue;  // a dial the figure hasn't (a G9 heel's on G8)
    EditableFigure::FootSet set{.dial = name, .value = value};
    if(const auto was = values.dials.find(name); was != values.dials.end())
      set.before = was->second;
    values.dials[name] = value;
    out.push_back(std::move(set));
  }
  // the bones', within their limits, each kept as it came out
  std::vector<EditableFigure::FootSet> bones;
  for(const PoseValue& turn : turns) {
    const auto bone = figure.rig().find(turn.bone);
    if(!bone)
      continue;
    const Bone& of = figure.rig().bones[*bone];
    bones.push_back({.bone = of.id, .axis = turn.axis, .before = turnOf(values, of.id, of.name, turn.axis)});
  }
  applyPose(values, figure.poseRig(), turns);
  for(EditableFigure::FootSet& set : bones) {
    const std::optional<float> now = turnOf(values, set.bone, set.bone, set.axis);
    if(now == set.before)
      continue;  // it poses nothing there
    set.value = now.value_or(0.0f);
    out.push_back(std::move(set));
  }
  return out;
}

// How many of the vertices of item `item` of `parts` its feet hold: which of an outfit's items is its shoe
size_t footVertices(const EditableFigure::Parts& parts, uint32_t item) {
  size_t count = 0;
  for(const EditableFigure::WornMesh& worn : parts.worn)
    if(worn.owner == item)
      for(const uint32_t bone : worn.strongest)
        count += bone < parts.rig.bones.size() && footish(parts.rig.bones[bone].name) ? 1 : 0;
  return count;
}

// Each texture of `material` (one put on) reading its image where `at` puts it among the figure's
void imagesAt(scene::Material& material, std::span<const uint32_t> at) {
  for(scene::TextureRef* texture : material.textures())
    if(texture->image)
      texture->image = *texture->image < at.size() ? std::optional(at[*texture->image]) : std::nullopt;
}
}  // namespace

std::expected<Redressed, std::string> wearItems(AssetStore&                  store,
                                                const Wearer&                wearer,
                                                std::span<const std::string> items,
                                                const LoadOptions&           options) {
  const auto              started = std::chrono::steady_clock::now();
  const AssetStore::InUse inUse(store);
  const EditableFigure&   figure = *wearer.figure;
  Redressed::Steps        stepTimes;
  const MaterialSource&   source = *wearer.materials;
  // each file an item of its own, after every file the figure was read from
  uint32_t filesRead = 1;
  for(const Surface& surface : source.base())
    filesRead = std::max(filesRead, surface.item + 1);
  // subdivided as the figure's body is, its images kept at the size the figure's are (the images it
  // holds, and those a restyle decodes for it, are of that size)
  LoadOptions wearing = options;
  wearing.subdivision = figure.subdivision();
  if(source.maxTextureSize() > 0)
    wearing.maxTextureSize = source.maxTextureSize();
  Builder builder(store, wearing);
  builder.wearOn(figure, *wearer.model, filesRead);
  std::vector<std::string> files;
  for(const std::string& file : items)
    if(std::ranges::none_of(files, [&](const std::string& f) { return pathKey(f) == pathKey(file); }))
      files.push_back(file);
  auto       stepped = started;  // each step's time, ended as the next begins
  const auto step    = [&](double Redressed::Steps::* into) {
    const auto now = std::chrono::steady_clock::now();
    stepTimes.*into += std::chrono::duration<double, std::milli>(now - stepped).count();
    stepped = now;
  };
  builder.readAhead(files);
  std::vector<std::string> failed;
  for(const std::string& file : files)
    if(std::string error = builder.addDuf(file); !error.empty())
      failed.push_back(std::move(error));
  // the keys and numbers of what it wears, and of what its scene file has it wear that it couldn't put on
  std::vector<std::string> taken  = wearer.takenKeys;
  int64_t                  lastId = wearer.lastId;
  for(const EditableFigure::Item& item : figure.items()) {
    taken.push_back(item.key);
    lastId = std::max(lastId, item.id);
  }
  std::vector<WornItem> asked;
  for(const std::string& file : files)
    asked.push_back({.asset = file});
  builder.finishItems(asked, taken, lastId);
  if(builder.wornItems().empty())
    return std::unexpected(!failed.empty() ?
                               failed.front() :
                               std::format("{} has nothing to wear", files.empty() ? std::string() : files.front()));
  core::throwIfStopped(wearing.stop);

  // what the figure's script puts on its add-ons, and a brow style's own materials
  for(uint32_t item = filesRead; item < builder.items(); ++item)
    for(const std::string_view brows : {kCardBrows, kFiberBrows})
      if(builder.hasNode(item, brows))
        builder.addPreset(std::format("{}{} MAT.duf", kBrowMaterials, brows == kCardBrows ? "Card Eyebrows" : "Fiber Eyebrows"), item);
  if(!wearer.asset.empty())
    if(const auto duf = store.file(wearer.asset))
      for(const Addon& addon : addonsOf(**duf))
        for(uint32_t item = filesRead; item < builder.items(); ++item)
          if(pathKey(builder.fileOf(item)) == pathKey(addon.file))
            for(const std::string& preset : addon.presets)
              builder.addPreset(preset, item);
  std::vector<Surface> base = builder.surfaces();
  builder.lowerSurfaces(base);
  builder.holdImages(source);
  std::vector<Builder::DecodedImage> images;
  std::exception_ptr                 decodeError;
  std::jthread                       decoding([&] {
    core::lowerThisThreadsPriority();
    try {
      images = builder.decodeImages();
    } catch(...) {
      decodeError = std::current_exception();
    }
  });
  step(&Redressed::Steps::read);
  builder.subdivideAll();
  builder.makeRibbons();
  builder.spreadFluxes();
  decoding.join();
  if(decodeError)
    std::rethrow_exception(decodeError);
  core::throwIfStopped(wearing.stop);
  builder.takeImages(std::move(images));
  step(&Redressed::Steps::drawn);

  // what it takes off: what the figure wore of the same garment
  std::vector<std::string> sources;
  for(const EditableFigure::Item& item : builder.wornItems())
    sources.insert(sources.end(), item.sources.begin(), item.sources.end());
  const std::vector<uint32_t> replaced = sameGarment(figure, sources);
  TakenOut                    left     = takeOut(figure, *wearer.model, source, replaced);
  Redressed                   out;
  for(const uint32_t item : replaced)
    out.takenOff.push_back(figure.items()[item].key);

  // what it brought, after what the figure has: its vertex sets, skins, parts, placements, materials,
  // images and lights each numbered on, its bones after the figure's (the builder's nodes are the
  // figure's, then those of the bones they brought)
  scene::Model&       model = left.model;
  const scene::Model& added = builder.out.model;
  const auto          sets = uint32_t(model.vertices.size()), skins = uint32_t(model.skins.size()),
                      parts = uint32_t(model.parts.size()), materials = uint32_t(model.materials.size()),
                      lights = uint32_t(model.lights.size());
  // its images after the figure's, each once: one the figure holds already (holdImages) is its
  std::vector<uint32_t> imageAt;
  for(const std::shared_ptr<const scene::Image>& image : added.images) {
    const auto found = std::ranges::find(model.images, image);
    imageAt.push_back(uint32_t(found - model.images.begin()));
    if(found == model.images.end())
      model.images.push_back(image);
  }
  model.nodes = added.nodes;
  for(const scene::Skin& skin : added.skins)
    model.skins.push_back(skin);
  for(size_t v = 0; v < added.vertices.size(); ++v) {
    scene::ModelVertices set = added.vertices[v];
    if(set.skin)
      *set.skin += skins;
    model.vertices.push_back(std::move(set));
  }
  std::vector<scene::Part>& allParts = model.parts.edit();
  for(scene::Part part : added.parts.items()) {
    part.vertices += sets;
    part.material += materials;
    allParts.push_back(std::move(part));
  }
  for(const scene::NodePlacement& placement : added.placements)
    model.placements.push_back({.part = placement.part + parts, .node = placement.node});
  for(scene::Material material : added.materials) {
    imagesAt(material, imageAt);
    model.materials.push_back(std::move(material));
  }
  model.surfaces.insert(model.surfaces.end(), added.surfaces.begin(), added.surfaces.end());
  model.lights.insert(model.lights.end(), added.lights.begin(), added.lights.end());
  out.materialWas = std::move(left.materialWas);
  out.materialWas.resize(model.materials.size());

  // the figure's parts with them: their meshes to fit, their items, the bones they brought
  EditableFigure::Parts& dressed  = left.parts;
  const auto             itemBase = uint32_t(dressed.items.size());
  for(EditableFigure::WornMesh& worn : builder.takeFollowers()) {
    worn.set += sets;
    if(worn.owner != kNoItem)
      worn.owner += itemBase;
    dressed.worn.push_back(std::move(worn));
  }
  const auto movedOn = [](std::vector<uint32_t>& places, uint32_t by) {
    for(uint32_t& place : places)
      place += by;
  };
  for(EditableFigure::Item item : builder.wornItems()) {
    movedOn(item.sets, sets);
    movedOn(item.skins, skins);
    movedOn(item.parts, parts);
    movedOn(item.materials, materials);
    movedOn(item.lights, lights);
    out.put.push_back(item.key);
    dressed.items.push_back(std::move(item));
  }
  dressed.rig = builder.rig();
  dressed.itemBones.insert(dressed.itemBones.end(), builder.itemBones().begin(), builder.itemBones().end());
  // a heel's file poses the figure's feet, which it rests shaped for (every heel in the library, G8 and
  // G9, sits around a flat foot with its heel below the floor): set once for the file, kept by the item
  // of it with the most of its vertices on the feet (an outfit's shoes, not its dress), so the feet go
  // back when that one comes off
  ShapeValues values = wearer.values;
  for(const std::string& file : files) {
    std::vector<uint32_t> ofFile;
    for(auto i = itemBase; i < dressed.items.size(); ++i)
      if(pathKey(dressed.items[i].asset) == pathKey(file))
        ofFile.push_back(i);
    if(ofFile.empty())
      continue;
    std::vector<EditableFigure::FootSet> feet = footPoseOf(store, file, figure, values);
    if(feet.empty())
      continue;
    uint32_t owner = ofFile.front();
    size_t   most  = 0;
    for(const uint32_t i : ofFile)
      if(const size_t on = ofFile.size() > 1 ? footVertices(dressed, i) : 0; on > most) {
        owner = i;
        most  = on;
      }
    for(const EditableFigure::FootSet& set : feet)
      out.feet.push_back({.dial = set.dial, .bone = set.bone, .axis = set.axis, .value = set.value});
    dressed.items[owner].feet = std::move(feet);
  }
  std::vector<double> areas = std::move(left.areas);
  for(size_t m = 0; m < added.materials.size(); ++m)
    areas.push_back(builder.out.materials->area(m));
  // its surfaces as they came, each knowing its item's key (finishItems gave the builder's theirs)
  std::vector<Surface> dressedBase = std::move(left.base);
  for(size_t m = 0; m < base.size(); ++m) {
    base[m].worn = builder.surfaces()[m].worn;
    dressedBase.push_back(std::move(base[m]));
  }
  out.materials = source.with(std::move(dressedBase), std::move(areas), builder.out.materials.get());
  out.figure    = std::make_shared<const EditableFigure>(store, figure, std::move(dressed));

  // fitted to the figure's shape and pose: what it had made comes out the same, shared; what was put
  // on is past the meshes the shape knows, so it is fitted whatever moved
  std::vector<std::optional<uint32_t>> wornWas = std::move(left.wornWas);
  wornWas.resize(out.figure->parts().worn.size());
  const std::shared_ptr<Shape> made = wearer.shape ? reshelved(*wearer.shape, wornWas) : nullptr;
  step(&Redressed::Steps::merged);
  Reshaped shaped = out.figure->reshape(store, values, model, made.get(), wearing.stop);
  step(&Redressed::Steps::fitted);
  out.model = std::move(shaped.model);
  out.pose  = std::move(shaped.pose);
  out.shape = std::move(shaped.shape);
  out.notes = std::move(builder.out.notes);
  out.notes.insert(out.notes.end(), failed.begin(), failed.end());
  out.notes.insert(out.notes.end(), shaped.notes.begin(), shaped.notes.end());
  out.materials->unheard(out.notes);  // said by the wear: a restyle doesn't tell them again
  if(std::string problem = out.model.firstProblem(); !problem.empty())
    return std::unexpected(std::format("{}: {}", files.front(), problem));
  out.ms    = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  out.steps = stepTimes;
  return out;
}

}  // namespace fv::daz
