// The rain on the figures' skin (the old renderer's Physics › Rain, its rain pass): a figure's settings are
// document data (doc::Prop::rain, an undo step), and what the rain leaves is made of the figure as it is drawn,
// a pass at a time on a thread of the session's own (m_rainer): once its figure, pose, turn or settings stop
// changing for a moment, the rain is run from a dry skin over its flatten's posed sets (scene::simulateRain),
// and what it left (each material's beads and tracks in its texture coordinates, and the damp) goes with every
// draw after it, in the scene's materials (RenderScene::water). Between passes the water rides the skin, as it
// lies in its texture coordinates; while the timeline plays no pass runs, and one runs for the frame it stops at.
#include "engine/session/session_rain.hpp"

#include "engine/doc/materials.hpp"
#include "engine/session/session.hpp"
#include "engine/session/session_draw.hpp"

#include <nvutils/logger.hpp>

#include <chrono>
#include <format>
#include <set>
#include <thread>

namespace fv::session {

namespace {
using Clock = std::chrono::steady_clock;
// after an edit, how long a pass waits for the next before it runs (the old renderer's kDebounce)
constexpr auto kSettle = std::chrono::milliseconds(250);
// which way is down moved enough to run again: about half a degree (the old renderer's kDownChange)
constexpr float kDownChange = 0.01f;
// world down
constexpr glm::vec3 kDown(0.0f, -1.0f, 0.0f);
// a pass's step's name
constexpr char kRainLabel[] = "Rain on {}";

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
}  // namespace

/// A figure's rain: what its last pass was asked for, and what the last that landed left
struct Session::SkinWater {
  std::shared_ptr<const scene::Model> model;  // the figure it was asked for, as drawn
  scene::NodePose                     pose;
  glm::vec3                           down{kDown};
  scene::SkinRain                     rain;
  bool                                asked = false;  // a pass was asked for
  uint64_t                            pass  = 0;      // the last asked for
  bool                                busy  = false;  // it hasn't landed yet
  /// What landed: each material's water; none, dry
  std::shared_ptr<const detail::SkinLayers> layers;
  SkinRainStats                             stats;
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

RainBody rainBodyOf(const scene::RenderScene& flat, std::span<const uint8_t> inWorld, std::span<const uint32_t> flags) {
  RainBody body;
  // the sets that hold the skin, and where each part's first placement stands it in the model
  std::set<uint32_t>                   sets;
  std::map<uint32_t, const glm::mat4*> placed;  // by part
  for(size_t p = 0; p < flat.placements.size(); ++p)
    if(p >= inWorld.size() || !inWorld[p])
      placed.try_emplace(flat.placements[p].part, &flat.placements[p].toWorld);
  for(size_t p = 0; p < flat.parts.size(); ++p) {
    const scene::Part& part = flat.parts[p];
    if(part.material < flags.size() && (flags[part.material] & scene::WaterTables::kTakes) != 0 && placed.contains(uint32_t(p)))
      sets.insert(part.vertices);
  }
  std::vector<int32_t>  group;
  std::vector<uint32_t> tris;
  std::vector<float>    uv;
  for(const uint32_t set : sets) {
    const scene::Vertices& vertices = flat.vertices[set];
    if(vertices.texCoords.size() != vertices.positions.size())
      continue;
    const auto first = uint32_t(body.positions.size());
    // the set where its first part's placement stands it: its posed vertices are the model's own space
    const glm::mat4* toModel = nullptr;
    for(size_t p = 0; p < flat.parts.size() && !toModel; ++p)
      if(flat.parts[p].vertices == set)
        if(const auto found = placed.find(uint32_t(p)); found != placed.end())
          toModel = found->second;
    for(const glm::vec3& position : vertices.positions)
      body.positions.push_back(toModel ? glm::vec3(*toModel * glm::vec4(position, 1.0f)) : position);
    for(const scene::Part& part : flat.parts) {
      if(part.vertices != set)
        continue;
      const size_t triangles = part.triangleCount();
      for(size_t t = 0; t < triangles; ++t) {
        for(size_t k = 0; k < 3; ++k) {
          const uint32_t index = part.indices[t * 3 + k];
          tris.push_back(first + index);
          uv.push_back(vertices.texCoords[index].x);
          uv.push_back(vertices.texCoords[index].y);
        }
        group.push_back(int32_t(part.material));
      }
    }
  }
  body.surface = scene::rainSurface(std::move(tris), std::move(uv), std::move(group));
  return body;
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
  return stats;
}

void Session::updateSkinRain() {
  const std::shared_ptr<const doc::Scene>& version = m_doc.scene;
  // what it no longer rains on dries: a prop gone, its rain off
  std::erase_if(m_skinWater, [&](const auto& entry) {
    const doc::Prop* prop  = version->find(entry.first);
    const bool       rains = prop && prop->rain && prop->rain->on && prop->model;
    if(rains)
      return false;
    if(entry.second->layers)
      ++m_skinWaterVersion;
    return true;
  });
  if(m_playback.playing)
    return;  // its frames ride the water as it is; a pass runs for the one it stops at
  for(const doc::Prop& prop : version->props) {
    if(prop.kind != doc::Prop::Kind::Daz || !prop.rain || !prop.rain->on || !prop.model || !doc::drawn(*version, prop))
      continue;
    std::shared_ptr<SkinWater>& water = m_skinWater[prop.id];
    if(!water)
      water = std::make_shared<SkinWater>();
    const glm::vec3 down = downOf(*version, prop);
    if(water->asked && water->model == prop.model && water->pose == prop.pose && water->rain == *prop.rain
       && glm::distance(water->down, down) <= kDownChange)
      continue;
    water->asked        = true;
    water->model        = prop.model;
    water->pose         = prop.pose;
    water->down         = down;
    water->rain         = *prop.rain;
    water->busy         = true;
    const uint64_t pass = ++water->pass;
    // the figure's flatten is the draw worker's: its last, which the draw of this version (if any) comes before
    m_drawer.post([this, id = prop.id, pass, down, rain = *prop.rain, flags = flagsOf(prop), name = prop.name,
                   asked = Clock::now(), latest = water] {
      std::shared_ptr<const scene::FlatProp> flat = m_drawCache->flatOf(id);
      if(!flat)
        return;
      m_rainer.post([this, id, pass, down, rain, flags, name, asked, latest, flat = std::move(flat)] {
        // a pass waits for the edits to pause: one asked for since takes its place
        std::this_thread::sleep_until(asked + kSettle);
        const auto              started = Clock::now();
        const detail::RainBody  body    = detail::rainBodyOf(flat->scene, flat->inWorld, flags);
        const scene::RainInput  in{.posed = body.positions, .down = glm::dvec3(down)};
        const scene::RainResult result = scene::simulateRain(body.surface, in, rain);
        auto layers = std::make_shared<const detail::SkinLayers>(scene::waterLayers(body.surface, in, result));
        const SkinRainStats stats{.beads   = int(result.beads.size()),
                                  .tracks  = int(result.tracks.size()),
                                  .landed  = result.landed,
                                  .runs    = result.runs,
                                  .dripped = result.dripped};
        LOGI(
            "Session: %s: rain on the skin, %d beads and %d tracks (%d drops landed, %d ran, %d dripped off) over %zu "
            "triangles in %.0f ms\n",
            name.c_str(), stats.beads, stats.tracks, stats.landed, stats.runs, stats.dripped, body.surface.triangles(),
            std::chrono::duration<double, std::milli>(Clock::now() - started).count());
        m_toUi([this, id, pass, layers = std::move(layers), stats, latest] {
          const auto found = m_skinWater.find(id);
          if(found == m_skinWater.end() || found->second != latest || latest->pass != pass)
            return;  // dried meanwhile, or a pass asked for since takes its place
          latest->layers = layers;
          latest->stats  = stats;
          latest->busy   = false;
          ++m_skinWaterVersion;
          if(m_skinRainListener)
            m_skinRainListener();
          drawScene();
        });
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
