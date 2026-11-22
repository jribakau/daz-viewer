// The rain on the figures' skin (the old renderer's Physics › Rain, its rain pass): a figure's settings are
// document data (doc::Prop::rain, an undo step), and what the rain leaves is made of the figure as the version
// that asked for it has it, a pass at a time on a thread of the session's own (m_rainer): once its figure, pose,
// turn or settings stop changing for a moment, the rain is run from a dry skin over its model posed as that
// version poses it (scene::simulateRain, on the cage of a SubD figure as the old renderer ran it), and what it
// left (each material's beads and tracks in its texture coordinates, and the damp) goes with every draw after
// it, in the scene's materials (RenderScene::water). A pass asked for while another waits takes its place; one
// asked for while another runs runs after it, the one running landing meanwhile. Between passes the water rides
// the skin, as it lies in its texture coordinates; while the timeline plays no pass runs, and one runs for the
// frame it stops at.
#include "engine/session/session_rain.hpp"

#include "engine/daz/editable.hpp"
#include "engine/doc/materials.hpp"
#include "engine/scene/skinning.hpp"
#include "engine/session/session.hpp"
#include "engine/session/session_wardrobe.hpp"

#include <nvutils/logger.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <format>
#include <optional>
#include <thread>
#include <unordered_map>

namespace fv::session {

namespace {
using Clock = std::chrono::steady_clock;
// after an edit, how long a pass waits for the next before it runs (the old renderer's kDebounce)
constexpr auto kSettle = std::chrono::milliseconds(250);
// how often a pass waiting for the edits to pause looks whether one asked for since took its place, or the
// session stops: a stop waits no longer than this
constexpr auto kSettleLook = std::chrono::milliseconds(25);
// which way is down moved enough to run again: about half a degree (the old renderer's kDownChange)
constexpr float kDownChange = 0.01f;
// world down
constexpr glm::vec3 kDown(0.0f, -1.0f, 0.0f);
// a pass's step's name
constexpr char kRainLabel[] = "Rain on {}";
// the fewest corners a polygon has to make a triangle
constexpr uint32_t kTriangle = 3;
// a vertex not welded yet
constexpr uint32_t kUnwelded = ~0u;

// Which way is down in `prop`'s own space, as `scene` stands it
glm::vec3 downOf(const doc::Scene& scene, const doc::Prop& prop) {
  const glm::mat3 linear(doc::toWorld(scene, prop));
  const glm::vec3 down = glm::inverse(linear) * kDown;
  return glm::length(down) > 0.0f ? glm::normalize(down) : kDown;
}

// What each of a prop's materials takes of the rain, by its drawn materials' surfaces (its model's)
std::vector<uint32_t> flagsOf(const doc::Prop& prop) {
  std::vector<uint32_t>     flags;
  const scene::MaterialSet* drawn = doc::drawnMaterials(prop);
  const std::vector<scene::SurfaceFacts>& surfaces = drawn && !drawn->surfaces.empty() ? drawn->surfaces : prop.model->surfaces;
  flags.reserve(surfaces.size());
  for(const scene::SurfaceFacts& facts : surfaces)
    flags.push_back(detail::waterFlagsOf(facts));
  return flags;
}

// Each node's matrix as `pose` stands it (none: as the model has it), in the model's own space: a parent comes
// before its children (flat_prop.cpp's nodesAt)
std::vector<glm::mat4> nodesOf(const scene::Model& model, const scene::NodePose& pose) {
  const bool             posed = pose.size() == model.nodes.size();
  std::vector<glm::mat4> nodes(model.nodes.size());
  for(size_t i = 0; i < model.nodes.size(); ++i) {
    const glm::mat4& local = posed ? pose[i] : model.nodes[i].local;
    const auto       up    = model.nodes[i].parent;
    nodes[i]               = (up && *up < i ? nodes[*up] : glm::mat4(1.0f)) * local;
  }
  return nodes;
}

// A position by its bits: the vertices a UV seam split from one stand at one, bit for bit
struct PositionBits {
  uint32_t x = 0, y = 0, z = 0;
  bool     operator==(const PositionBits&) const = default;
};
struct PositionHash {
  size_t operator()(const PositionBits& p) const {
    // FNV-1a's prime, a word at a time
    constexpr uint64_t kPrime = 1099511628211ull;
    return size_t((((uint64_t(p.x) * kPrime) ^ p.y) * kPrime) ^ p.z);
  }
};
PositionBits bitsOf(const glm::vec3& p) {
  return {std::bit_cast<uint32_t>(p.x), std::bit_cast<uint32_t>(p.y), std::bit_cast<uint32_t>(p.z)};
}

// A set's triangles for the rain: three corners each, their texture coordinates and its material
struct SetTriangles {
  std::vector<uint32_t> tris;    // the set's own vertices (a cage's, or the welded ones)
  std::vector<float>    uv;      // six a triangle
  std::vector<int32_t>  group;   // the model's material
  std::vector<uint32_t> vertex;  // each vertex of `tris`: the set's vertex it is
};

// A SubD set's cage polygons fanned from their first corner, in their order (the old renderer's rainSurface of a
// refined mesh), each of its part's material; none when the cage isn't the set's (a vertex count or a part
// count of its own)
std::optional<SetTriangles> cageTriangles(const detail::RainCage&             cage,
                                          const scene::ModelVertices&         set,
                                          std::span<const scene::Part* const> parts) {
  const daz::PolygonMesh& mesh      = *cage.mesh;
  const daz::UvSet&       uvs       = *cage.uvs;
  const size_t            cageCount = set.vertices.positions.size();
  if(mesh.positions.size() != cageCount || mesh.materialOf.size() != mesh.polygonCount() || mesh.polygonStart.empty())
    return std::nullopt;
  // the groups drawn (a polygon of three corners or more in it), each a part on the set in their order, as the
  // figure's builder made them
  std::vector<uint8_t> drawn(cage.groups, 0);
  for(size_t p = 0; p < mesh.polygonCount(); ++p)
    if(const uint32_t g = mesh.materialOf[p]; g < drawn.size() && mesh.polygonStart[p + 1] - mesh.polygonStart[p] >= kTriangle)
      drawn[g] = 1;
  std::vector<int32_t> materialOf(cage.groups, -1);
  size_t               next = 0;
  for(size_t g = 0; g < cage.groups; ++g)
    if(drawn[g]) {
      if(next >= parts.size())
        return std::nullopt;
      materialOf[g] = int32_t(parts[next++]->material);
    }
  if(next != parts.size())
    return std::nullopt;
  SetTriangles out;
  for(size_t p = 0; p < mesh.polygonCount(); ++p) {
    const uint32_t first = mesh.polygonStart[p], end = mesh.polygonStart[p + 1];
    const uint32_t g = mesh.materialOf[p];
    if(end - first < kTriangle || g >= materialOf.size() || materialOf[g] < 0 || end > mesh.corners.size())
      continue;
    for(uint32_t c = first + 1; c + 1 < end; ++c) {
      for(const uint32_t corner : {first, c, c + 1}) {
        const uint32_t position = mesh.corners[corner];
        if(position >= cageCount)
          return std::nullopt;
        const uint32_t  at = uvs.of(uint32_t(p), position);
        const glm::vec2 uv = at < uvs.uvs.size() ? uvs.uvs[at] : glm::vec2(0.0f);
        out.tris.push_back(position);
        out.uv.push_back(uv.x);
        out.uv.push_back(uv.y);
      }
      out.group.push_back(materialOf[g]);
    }
  }
  out.vertex.resize(cageCount);
  for(uint32_t v = 0; v < cageCount; ++v)
    out.vertex[v] = v;
  return out;
}

// A set's parts' triangles in their order, each vertex welded to the first at its position (a UV seam's two
// sides one), each corner's texture coordinates its vertex's; none without texture coordinates
std::optional<SetTriangles> weldedTriangles(const scene::ModelVertices& set, std::span<const scene::Part* const> parts) {
  const scene::Vertices& vertices = set.vertices;
  const size_t           count    = vertices.positions.size();
  if(count == 0 || vertices.texCoords.size() != count)
    return std::nullopt;
  SetTriangles                                             out;
  std::vector<uint32_t>                                    welded(count, kUnwelded);
  std::unordered_map<PositionBits, uint32_t, PositionHash> at;
  const auto                                               weld = [&](uint32_t index) {
    if(welded[index] == kUnwelded) {
      const auto [found, fresh] = at.try_emplace(bitsOf(vertices.positions[index]), uint32_t(out.vertex.size()));
      if(fresh)
        out.vertex.push_back(index);
      welded[index] = found->second;
    }
    return welded[index];
  };
  for(const scene::Part* part : parts) {
    const size_t triangles = part->triangleCount();
    for(size_t t = 0; t < triangles; ++t) {
      const uint32_t* corners = &part->indices[t * 3];
      if(corners[0] >= count || corners[1] >= count || corners[2] >= count)
        continue;  // past the set: never drawn either
      for(size_t k = 0; k < 3; ++k) {
        out.tris.push_back(weld(corners[k]));
        out.uv.push_back(vertices.texCoords[corners[k]].x);
        out.uv.push_back(vertices.texCoords[corners[k]].y);
      }
      out.group.push_back(int32_t(part->material));
    }
  }
  return out;
}
}  // namespace

/// A figure's rain: what its last pass was asked for, and what the last that landed left. The UI thread's, but
/// for what says the rainer's.
struct Session::SkinWater {
  std::shared_ptr<const scene::Model> model;  // the figure it was asked for, as the version had it
  scene::NodePose                     pose;
  glm::vec3                           down{kDown};
  scene::SkinRain                     rain;
  std::vector<uint32_t>               hidden, flags;  // its sets hidden, its materials' flags
  bool                                asked = false;  // a pass was asked for
  bool                                busy  = false;  // the last asked for hasn't landed yet
  /// The last pass asked for, which the rainer reads: one that finds another asked for since leaves it its
  /// place; dried, none is
  std::atomic<uint64_t> pass{0};
  std::atomic<int>      ran{0};  ///< the passes the rainer ran
  /// What landed: each material's water; none, dry
  std::shared_ptr<const detail::SkinLayers> layers;
  SkinRainStats                             stats;
  /// The rainer's alone: the skin its last pass ran on, and what it was made of (its model's parts, the sets
  /// hidden, the materials' flags, the cages), so a pass of another pose or shape makes only its positions
  struct Kept {
    scene::SharedVector<scene::Part>        parts;
    std::vector<uint32_t>                   hidden, flags;
    std::vector<detail::RainCage>           cages;
    std::shared_ptr<const detail::RainSkin> skin;
  };
  Kept kept;
};

namespace detail {

uint32_t waterFlagsOf(const scene::SurfaceFacts& facts) {
  using Kind     = scene::SurfaceKind;
  uint32_t flags = 0;
  if(facts.kind == Kind::Skin || facts.kind == Kind::Nails)
    flags |= scene::WaterTables::kTakes;
  if(facts.kind == Kind::Skin || facts.kind == Kind::Cornea || facts.kind == Kind::Eye || facts.kind == Kind::Mouth
     || facts.kind == Kind::Teeth)
    flags |= scene::WaterTables::kKeepsDry;
  return flags;
}

std::vector<RainCage> rainCagesOf(const daz::EditableFigure& figure, const scene::Model& model) {
  std::vector<RainCage> cages;
  const auto            add = [&](uint32_t set, const std::shared_ptr<const daz::PolygonMesh>& mesh,
                                  const std::shared_ptr<const daz::UvSet>& uvs, size_t groups) {
    if(set < model.vertices.size() && model.vertices[set].subdivision && mesh && uvs)
      cages.push_back({.set = set, .mesh = mesh, .uvs = uvs, .groups = groups});
  };
  for(const daz::EditableFigure::OwnMesh& own : figure.parts().meshes)
    add(own.set, own.mesh, own.uvs, own.groups);
  for(const daz::EditableFigure::WornMesh& worn : figure.parts().worn)
    add(worn.set, worn.mesh, worn.uvs, worn.groups);
  return cages;
}

RainSkin rainSkinOf(const scene::Model& model, std::span<const RainCage> cages, std::span<const uint32_t> hidden, std::span<const uint32_t> flags) {
  RainSkin     skin;
  const size_t setCount = model.vertices.size();
  // the sets that hold the skin: a part of a material that takes water is on it, and it shows
  std::vector<uint8_t> takes(setCount, 0);
  for(const scene::Part& part : model.parts)
    if(part.vertices < setCount && part.material < flags.size()
       && (flags[part.material] & scene::WaterTables::kTakes) != 0 && !std::ranges::binary_search(hidden, part.vertices))
      takes[part.vertices] = 1;
  std::vector<uint32_t> tris;
  std::vector<float>    uv;
  std::vector<int32_t>  group;
  for(uint32_t s = 0; s < setCount; ++s) {
    const scene::ModelVertices& set = model.vertices[s];
    if(!takes[s] || set.strands)
      continue;
    std::vector<const scene::Part*> parts;  // on it, in the model's order
    for(const scene::Part& part : model.parts)
      if(part.vertices == s)
        parts.push_back(&part);
    std::optional<SetTriangles> made;
    if(set.subdivision) {
      const auto cage = std::ranges::find(cages, s, &RainCage::set);
      if(cage != cages.end() && cage->mesh && cage->uvs)
        made = cageTriangles(*cage, set, parts);
    } else
      made = weldedTriangles(set, parts);
    if(!made)
      continue;
    const auto first = uint32_t(skin.vertex.size());
    for(const uint32_t t : made->tris)
      tris.push_back(first + t);
    uv.insert(uv.end(), made->uv.begin(), made->uv.end());
    group.insert(group.end(), made->group.begin(), made->group.end());
    skin.vertex.insert(skin.vertex.end(), made->vertex.begin(), made->vertex.end());
    skin.set.resize(skin.vertex.size(), s);
  }
  skin.surface = scene::rainSurface(std::move(tris), std::move(uv), std::move(group));
  return skin;
}

std::vector<glm::vec3> rainPositions(const RainSkin& skin, const scene::Model& model, const scene::NodePose& pose) {
  std::vector<glm::vec3> out(skin.vertex.size(), glm::vec3(0.0f));
  if(skin.vertex.empty())
    return out;
  const std::vector<glm::mat4>                     nodes = nodesOf(model, pose);
  std::map<uint32_t, scene::detail::JointMatrices> joints;  // by skin, as they are needed
  std::map<uint32_t, std::vector<glm::vec3>>       posed;   // by set
  const auto                                       posedSet = [&](uint32_t s) -> const std::vector<glm::vec3>& {
    if(const auto found = posed.find(s); found != posed.end())
      return found->second;
    const scene::ModelVertices& set = model.vertices[s];
    scene::Vertices             at;
    at.positions       = set.vertices.positions;
    const size_t count = at.positions.size();
    const bool   fit =
        set.skin && *set.skin < model.skins.size()
        && std::ranges::all_of(
            set.influences,
            [&](const scene::Influences& in) { return in.joints.size() == count && in.weights.size() == count; });
    if(fit) {
      auto found = joints.find(*set.skin);
      if(found == joints.end())
        found = joints.emplace(*set.skin, scene::detail::jointsOf(model.skins[*set.skin], nodes)).first;
      scene::detail::poseVertices(set, found->second, at);
    } else if(!set.skin) {
      // placed where its first part's node stands it
      for(const scene::NodePlacement& placement : model.placements)
        if(placement.part < model.parts.size() && model.parts[placement.part].vertices == s && placement.node < nodes.size()) {
          for(glm::vec3& p : at.positions)
            p = glm::vec3(nodes[placement.node] * glm::vec4(p, 1.0f));
          break;
        }
    }
    return posed.emplace(s, std::move(at.positions)).first->second;
  };
  for(size_t k = 0; k < skin.vertex.size(); ++k) {
    const uint32_t s = skin.set[k];
    if(s >= model.vertices.size())
      continue;
    const std::vector<glm::vec3>& positions = posedSet(s);
    if(skin.vertex[k] < positions.size())
      out[k] = positions[skin.vertex[k]];
  }
  return out;
}

std::shared_ptr<const scene::WaterTables> sceneWater(uint32_t                                         materials,
                                                     const std::map<uint32_t, uint32_t>&              bases,
                                                     const std::map<uint32_t, std::vector<uint32_t>>& flags,
                                                     const std::map<uint32_t, std::shared_ptr<const SkinLayers>>& layers) {
  std::vector<std::pair<uint32_t, const scene::WaterLayer*>> placed;
  std::vector<uint32_t>                                      kinds(materials, 0);
  bool                                                       any = false;
  for(const auto& [prop, base] : bases) {
    const auto own = flags.find(prop);
    if(own == flags.end())
      continue;
    for(size_t m = 0; m < own->second.size() && base + m < materials; ++m) {
      kinds[base + m] = own->second[m];
      any             = any || own->second[m] != 0;
    }
    const auto water = layers.find(prop);
    if(water == layers.end() || !water->second)
      continue;
    for(const auto& [material, layer] : *water->second)
      if(material >= 0 && size_t(material) < own->second.size() && (own->second[size_t(material)] & scene::WaterTables::kTakes) != 0)
        placed.emplace_back(base + uint32_t(material), &layer);
  }
  if(!any && placed.empty())
    return nullptr;
  scene::WaterTables tables = scene::packWater(materials, placed);
  for(size_t m = 0; m < tables.grids.size(); ++m)
    tables.grids[m].flags = kinds[m];
  return std::make_shared<const scene::WaterTables>(std::move(tables));
}

}  // namespace detail

void Session::setSkinRain(uint32_t id, const scene::SkinRain& rain, std::string kind, doc::History::Merge merge) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || prop->kind != doc::Prop::Kind::Daz)
    return;
  const scene::SkinRain held = rain.clamped();
  if(prop->rain == held)
    return;
  doc::Prop changed = *prop;
  changed.rain      = held;
  edit(doc::withProp(*m_doc.scene, changed), std::format(kRainLabel, changed.name), std::move(kind), merge);
}

Session::SkinRainStats Session::skinRainStats(uint32_t id) const {
  const auto found = m_skinWater.find(id);
  if(found == m_skinWater.end())
    return {};
  SkinRainStats stats = found->second->stats;
  stats.busy          = found->second->busy;
  stats.passes        = found->second->ran.load();
  return stats;
}

void Session::updateSkinRain() {
  const std::shared_ptr<const doc::Scene>& version = m_doc.scene;
  // what it no longer rains on dries: a prop gone, its rain off; a pass asked for of it runs no more
  std::erase_if(m_skinWater, [&](const auto& entry) {
    const doc::Prop* prop  = version->find(entry.first);
    const bool       rains = prop && prop->rain && prop->rain->on && prop->model;
    if(rains)
      return false;
    entry.second->pass.fetch_add(1);
    if(entry.second->layers)
      ++m_skinWaterVersion;
    return true;
  });
  if(m_playback.playing)
    return;  // its frames ride the water as it is; a pass runs for the one it stops at (pause, a draw)
  for(const doc::Prop& prop : version->props) {
    if(prop.kind != doc::Prop::Kind::Daz || !prop.rain || !prop.rain->on || !prop.model || !doc::drawn(*version, prop))
      continue;
    std::shared_ptr<SkinWater>& water = m_skinWater[prop.id];
    if(!water)
      water = std::make_shared<SkinWater>();
    const glm::vec3       down   = downOf(*version, prop);
    std::vector<uint32_t> hidden = hiddenSets(prop), flags = flagsOf(prop);
    if(water->asked && water->model == prop.model && water->pose == prop.pose && water->rain == *prop.rain
       && water->hidden == hidden && water->flags == flags && glm::distance(water->down, down) <= kDownChange)
      continue;
    water->asked        = true;
    water->model        = prop.model;
    water->pose         = prop.pose;
    water->down         = down;
    water->rain         = *prop.rain;
    water->hidden       = hidden;
    water->flags        = flags;
    water->busy         = true;
    const uint64_t pass = water->pass.fetch_add(1) + 1;
    // the figure as this version has it (its model, its pose, what it hides), not as the draw worker last
    // flattened it: the pass is of what asked for it, whatever was drawn before
    m_rainer.post([this, id = prop.id, pass, down, rain = *prop.rain, flags = std::move(flags),
                   hidden = std::move(hidden), model = prop.model, pose = prop.pose, figure = prop.figure,
                   name = prop.name, asked = Clock::now(), latest = water, stop = m_rainStop.get_token()] {
      const auto superseded = [&] { return latest->pass.load() != pass || stop.stop_requested(); };
      // a pass waits for the edits to pause: one asked for since takes its place
      for(auto now = Clock::now(); now < asked + kSettle; now = Clock::now()) {
        if(superseded())
          return;
        std::this_thread::sleep_for(std::min<Clock::duration>(asked + kSettle - now, kSettleLook));
      }
      if(superseded())
        return;
      const auto started = Clock::now();
      // the skin: its last pass's while its model's parts, what it hides and its materials stay as they were
      std::vector<detail::RainCage> cages = figure ? detail::rainCagesOf(*figure, *model) : std::vector<detail::RainCage>();
      SkinWater::Kept& kept = latest->kept;
      if(!kept.skin || !kept.parts.shares(model->parts) || kept.hidden != hidden || kept.flags != flags || kept.cages != cages) {
        auto skin = std::make_shared<const detail::RainSkin>(detail::rainSkinOf(*model, cages, hidden, flags));
        kept = {.parts = model->parts, .hidden = hidden, .flags = flags, .cages = std::move(cages), .skin = std::move(skin)};
      }
      const std::shared_ptr<const detail::RainSkin> skin      = kept.skin;
      const std::vector<glm::vec3>                  positions = detail::rainPositions(*skin, *model, pose);
      const scene::RainInput                        in{.posed = positions, .down = glm::dvec3(down)};
      const scene::RainResult                       result = scene::simulateRain(skin->surface, in, rain, stop);
      if(stop.stop_requested())
        return;
      latest->ran.fetch_add(1);
      auto layers = std::make_shared<const detail::SkinLayers>(scene::waterLayers(skin->surface, in, result));
      const SkinRainStats stats{.beads   = int(result.beads.size()),
                                .tracks  = int(result.tracks.size()),
                                .landed  = result.landed,
                                .runs    = result.runs,
                                .dripped = result.dripped};
      LOGI(
          "Session: %s: rain on the skin, %d beads and %d tracks (%d drops landed, %d ran, %d dripped off) over %zu "
          "triangles in %.0f ms\n",
          name.c_str(), stats.beads, stats.tracks, stats.landed, stats.runs, stats.dripped, skin->surface.triangles(),
          std::chrono::duration<double, std::milli>(Clock::now() - started).count());
      m_toUi([this, id, pass, layers = std::move(layers), stats, latest, figure, materials = model->materials.size()] {
        const auto found = m_skinWater.find(id);
        if(found == m_skinWater.end() || found->second != latest)
          return;  // dried meanwhile
        const bool newest = latest->pass.load() == pass;
        if(!newest) {
          // one asked for while it ran runs after it: it lands meanwhile (a drag shows where it got to), where its
          // materials are still the figure's (a wear or a take-off numbers them otherwise)
          const doc::Prop* prop = m_doc.scene->find(id);
          if(!prop || prop->figure != figure || !prop->model || prop->model->materials.size() != materials)
            return;
        }
        latest->layers = layers;
        latest->stats  = stats;
        latest->busy   = !newest;
        ++m_skinWaterVersion;
        if(m_skinRainListener)
          m_skinRainListener();
        drawScene();
      });
    });
    if(m_skinRainListener)
      m_skinRainListener();
  }
}

std::function<std::shared_ptr<const scene::WaterTables>(const scene::RenderScene&, const std::map<uint32_t, uint32_t>&)> Session::skinWaterOf(
    const std::shared_ptr<const doc::Scene>& version) const {
  std::map<uint32_t, std::vector<uint32_t>>                     flags;
  std::map<uint32_t, std::shared_ptr<const detail::SkinLayers>> layers;
  for(const doc::Prop& prop : version->props) {
    if(!prop.model || prop.model->surfaces.empty())
      continue;
    flags.emplace(prop.id, flagsOf(prop));
    if(const auto found = m_skinWater.find(prop.id);
       found != m_skinWater.end() && found->second->layers && prop.rain && prop.rain->on)
      layers.emplace(prop.id, found->second->layers);
  }
  return [flags = std::move(flags), layers = std::move(layers)](const scene::RenderScene&           scene,
                                                                const std::map<uint32_t, uint32_t>& bases) {
    return detail::sceneWater(uint32_t(scene.materials.size()), bases, flags, layers);
  };
}

}  // namespace fv::session
