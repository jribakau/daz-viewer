// The backdrop's plants (session_plants.hpp): the kit read on a worker of its own, the land and a planet
// planted for the eye on another, each cut drawn with the document's scene.

#include "engine/session/session.hpp"
#include "engine/session/session_plants.hpp"

#include "engine/core/parallel.hpp"
#include "engine/scene/world_draw.hpp"

#include <nvutils/logger.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>

namespace fv::session {

namespace {

using Clock = std::chrono::steady_clock;
using Kind  = scene::Backdrop::Kind;

double msSince(Clock::time_point from) {
  return std::chrono::duration<double, std::milli>(Clock::now() - from).count();
}

/// What the grass and the drifts are made of
constexpr std::array<std::string_view, 3> kTileRoles = {"grass", "flower", "fern"};
/// Reading the kit's plants or planting a cut takes this long or more, ms: said in the log
constexpr double kSlowMs = 20.0;
/// A plant grows in by steps of its size (plants::grownAt): fewer the further it is seen from, where it is
/// a few pixels whole and a step of it under one (the old renderer's plantSteps)
uint8_t plantSteps(float reach) {
  constexpr float kNear = 300.0F, kMiddle = 1000.0F, kFar = 3000.0F;
  return reach < kNear ? 8 : reach < kMiddle ? 6 : reach < kFar ? 4 : 3;
}
/// A quad's plants reach this share of its width from its middle at the least (a plant over a steep quad's
/// corners from its middle: `round` bounds them all)
constexpr double kRoundShare = 0.8;
/// A planet's tile is kept off a floor of the scene's by its middle's square, this share of its size each way
/// from its middle, and only near the floor's height (the old renderer's: twice kOverhead)
constexpr float kTileMiddleShare = 0.35F;
constexpr float kNearFloorTimes  = 2.0F;
/// The land's ground is the kit's ground's colour, darkened so for a wood where the kit gives none
const glm::vec3 kWoodsDarker{0.45F, 0.5F, 0.45F};
/// What the land reflects from afar where its kit doesn't say
const glm::vec3 kLandAlbedo{0.03F, 0.05F, 0.02F};

/// The roles a backdrop plants: the land's own, or every role a planet's biomes plant
std::set<std::string> rolesOf(const scene::Backdrop& backdrop, double clearing) {
  std::set<std::string> out;
  if(backdrop.isPlanet()) {
    for(const std::string_view role : plants::kStandingRoles)
      if(role != plants::kGrownRole || backdrop.mature)
        out.emplace(role);
    for(const std::string_view role : kTileRoles)
      out.emplace(role);
    return out;
  }
  const plants::Land land = plants::landOf(backdrop, clearing);
  for(const std::string& role : plants::roles(land))
    out.insert(role);
  return out;
}

/// The kit's ground a land is drawn with
std::string groundKindOf(Kind kind) {
  return kind == Kind::Forest ? "forest" : "meadow";
}

/// Whether what stands in the scene is the same as it was measured
bool sameBounds(const std::map<uint32_t, scene::Bounds>& a, const std::map<uint32_t, scene::Bounds>& b) {
  return std::ranges::equal(a, b, [](const auto& x, const auto& y) {
    return x.first == y.first && x.second.min == y.second.min && x.second.max == y.second.max;
  });
}

/// A variant's parts at `place` into `out`
void placeVariant(const plants::Garden& garden, const plants::Garden::Variant& v, const glm::mat4& place, std::vector<scene::Placement>& out) {
  const glm::mat4 to = place * v.base;
  for(const uint32_t part : v.parts)
    out.push_back({.part = part, .toWorld = to});
  (void)garden;
}

/// What stands in `scene` over its floor `floor` (the old renderer's readStanding): the triangles of the
/// parts a prop placed that no skin poses, their heights over the floor
plants::Standing standingOf(const scene::RenderScene& scene, float floor, const std::function<bool(uint32_t, uint32_t)>& skinned) {
  struct Drawn {
    const scene::Part* part = nullptr;
    glm::mat4          toWorld{1.0f};
  };
  std::vector<Drawn> drawn;
  glm::vec2          lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
  for(const scene::Placement& placed : scene.placements) {
    if(placed.prop == 0 || placed.part >= scene.parts.size() || (skinned && skinned(placed.prop, placed.modelPart)))
      continue;
    const scene::Part& part = scene.parts[placed.part];
    if(part.vertices >= scene.vertices.size())
      continue;
    drawn.push_back({&part, placed.toWorld});
    for(const uint32_t i : part.indices) {
      const glm::vec3 p = glm::vec3(placed.toWorld * glm::vec4(scene.vertices[part.vertices].positions[i], 1.0f));
      lo                = glm::min(lo, glm::vec2(p.x, p.z));
      hi                = glm::max(hi, glm::vec2(p.x, p.z));
    }
  }
  if(drawn.empty())
    return {};
  plants::Standing standing(lo, hi);
  const glm::vec3  down(0.0f, floor, 0.0f);
  for(const Drawn& d : drawn) {
    const std::vector<glm::vec3>& positions = scene.vertices[d.part->vertices].positions;
    const auto at = [&](uint32_t i) { return glm::vec3(d.toWorld * glm::vec4(positions[i], 1.0f)) - down; };
    for(size_t t = 0; t + 2 < d.part->indices.size(); t += 3)
      standing.add(at(d.part->indices[t]), at(d.part->indices[t + 1]), at(d.part->indices[t + 2]));
  }
  return standing;
}

}  // namespace

namespace detail {

/// What the planting worker made last, kept while it is asked for the same
struct Plants::Made {
  // the garden drawn: the kit's models and the tiles' meshes for these covers
  std::shared_ptr<const plants::Garden> base;
  std::vector<plants::Cover>            covers;
  int                                   seed = 0;
  std::shared_ptr<const plants::Garden> garden;
  std::vector<plants::TileKind>         kinds;  // a planet's tiles, as the garden's tiles are (Garden::tiles)
  // the land's ground
  std::optional<plants::Land>               groundFor;  // the land's shape it is made for
  plants::KitGround                         groundOf;   // and the kit's ground it is coloured by
  std::shared_ptr<const plants::GroundMaps> groundMaps;
  std::shared_ptr<const PlantsCut::Ground>  ground;
  // the land's layers, scattered
  std::optional<plants::Land>             layersFor;
  std::shared_ptr<const plants::Garden>   layersOf;
  std::shared_ptr<const plants::Standing> layersBy;
  std::vector<scene::Placement>           layers;
  uint64_t                                layerPlants = 0;
  // the land's tiles as last laid
  std::vector<plants::Tile> grassWas;
  // a planet's quads' plants as last shown, and its tiles' grounds
  struct Shown {
    std::shared_ptr<const world::ChunkExtra> extra;
    glm::dvec3                               from{1.0e30};
    std::vector<scene::Placement>            placements;
    uint64_t                                 plants = 0;
  };
  std::map<world::Quad, Shown>            shown;
  std::shared_ptr<const plants::Garden>   shownOf;
  std::shared_ptr<const plants::Standing> shownBy;
  plants::GrassWas                        planetWas;
  std::shared_ptr<const world::World>     planetWasOf;
};

Plants::Plants(ToUi toUi, std::function<void()> cut, std::function<void()> state)
    : m_toUi(std::move(toUi))
    , m_cutChanged(std::move(cut))
    , m_stateChanged(std::move(state))
    , m_made(std::make_unique<Made>()) {
  // what they make yields to the frames and the UI, as the loaders' work does
  m_reader.post([] { core::lowerThisThreadsPriority(); });
  m_planter.post([] { core::lowerThisThreadsPriority(); });
}

Plants::~Plants() {
  stop();
}

void Plants::stop() {
  ++m_asked;
  if(m_readStop)
    m_readStop->store(true);
  m_stillness.stop();
  m_reader.stop();
  m_planter.stop();
}

void Plants::setKitFolder(const std::filesystem::path& folder) {
  if(folder == m_kitFolder)
    return;
  m_kitFolder = folder;
  kitChanged();
}

void Plants::kitChanged() {
  // what was read is of the folder as it was: read again as it is now
  if(m_readStop)
    m_readStop->store(true);
  m_readStop.reset();
  m_reading = false;
  ++m_readsAsked;
  m_kit.reset();
  m_models.clear();
  m_base.reset();
  m_roles.clear();
  m_grounds.clear();
  m_info.error.clear();
  m_info.kit = {};
  // its status, off the UI thread (a small file)
  const uint64_t asked = ++m_statusAsked;
  m_reader.post([this, folder = m_kitFolder, asked] {
    const plants::KitStatus status = folder.empty() ? plants::KitStatus{} : plants::kitStatus(folder);
    m_toUi([this, status, asked] {
      if(asked != m_statusAsked)
        return;
      m_info.kit = status;
      if(m_stateChanged)
        m_stateChanged();
    });
  });
  want(m_backdrop);
  planPlanet();
}

void Plants::want(const scene::Backdrop& backdrop) {
  const bool was = m_wanted;
  m_backdrop     = backdrop;
  m_wanted       = plants::planted(plants::landOf(backdrop, m_clearing)) || backdrop.isPlanet();
  if(!m_wanted) {
    ++m_asked;
    if(m_cut) {
      m_cut.reset();
      ++m_cutVersion;
    }
    m_info.stand  = Info::Stand::Off;
    m_info.plants = m_info.instances = 0;
    m_planetPlan                     = {};
    if(was && m_stateChanged)
      m_stateChanged();
    return;
  }
  read();
  planPlanet();
  plant();
}

void Plants::read() {
  if(m_kitFolder.empty()) {
    m_info.stand = Info::Stand::Missing;
    return;
  }
  // the roles it plants that the garden hasn't, or its ground: read
  const std::set<std::string> roles      = rolesOf(m_backdrop, m_clearing);
  const std::string           groundKind = m_backdrop.isPlanet() ? std::string() : groundKindOf(m_backdrop.kind);
  const bool                  hasRoles   = std::ranges::includes(m_roles, roles);
  const bool                  hasGround  = groundKind.empty() || m_grounds.contains(groundKind);
  if(m_kit && hasRoles && hasGround) {
    if(!m_base || m_roles != roles) {
      // a garden of these roles alone, of what is read: none is read again
      std::vector<std::shared_ptr<const plants::PlantModel>> models;
      for(const plants::KitPlant& plant : m_kit->plants)
        if(roles.contains(plant.role))
          if(const auto found = m_models.find(plant.file); found != m_models.end())
            models.push_back(found->second);
      m_base  = std::make_shared<const plants::Garden>(plants::gardenOf(models));
      m_roles = roles;
    }
    return;
  }
  if(m_reading)
    return;  // what it reads is followed by another read once it lands
  m_reading            = true;
  m_info.stand         = Info::Stand::Reading;
  m_readStop           = std::make_shared<std::atomic<bool>>(false);
  const uint64_t asked = ++m_readsAsked;
  if(m_stateChanged)
    m_stateChanged();
  m_reader.post([this, folder = m_kitFolder, kit = m_kit, have = m_models, roles, groundKind, asked, stop = m_readStop] {
    const auto  started = Clock::now();
    std::string error;
    bool        missing = false;
    auto        list    = kit;
    if(!list) {
      auto read = plants::readKitList(folder);
      if(read)
        list = std::make_shared<const plants::KitList>(std::move(*read));
      else {
        error   = read.error().what;
        missing = read.error().missing;
      }
    }
    std::map<std::filesystem::path, std::shared_ptr<const plants::PlantModel>> models;
    std::shared_ptr<const plants::GroundMaps>                                  ground;
    std::vector<std::string>                                                   notes;
    if(list) {
      // the plants of the roles not read before, side by side (each file's images are decoded on the import's
      // own threads)
      std::vector<const plants::KitPlant*> toRead;
      for(const plants::KitPlant& plant : list->plants)
        if(roles.contains(plant.role) && !have.contains(plant.file))
          toRead.push_back(&plant);
      std::vector<std::expected<plants::PlantModel, std::string>> read(toRead.size(), std::unexpected(std::string()));
      std::stop_source                                            cancel;
      core::parallelFor(toRead.size(), core::backgroundThreads(), [&](size_t i) {
        if(stop->load()) {
          cancel.request_stop();
          return;
        }
        read[i] = plants::readPlant(*toRead[i], cancel.get_token());
      });
      for(size_t i = 0; i < toRead.size(); i++) {
        if(read[i])
          models[toRead[i]->file] = std::make_shared<const plants::PlantModel>(std::move(*read[i]));
        else if(!read[i].error().empty())
          notes.push_back(read[i].error());
      }
      if(!groundKind.empty())
        if(const auto found = list->ground.find(groundKind); found != list->ground.end())
          ground = std::make_shared<const plants::GroundMaps>(plants::readGround(found->second, groundKind, notes));
    }
    const double ms = msSince(started);
    if(list && ms >= kSlowMs)
      LOGI("Plants: %zu of the kit's plants read in %.0f ms\n", models.size(), ms);
    m_toUi([this, list, models = std::move(models), ground, groundKind, notes = std::move(notes), error, missing, asked, ms]() mutable {
      if(asked != m_readsAsked)
        return;  // of the kit as it was
      m_reading = false;
      if(!list) {
        // a folder not filled yet is the World tab's to offer; a kit that is there and can't be read is a fault
        m_info.stand = Info::Stand::Missing;
        m_info.error = missing ? std::string() : error;
        if(m_stateChanged)
          m_stateChanged();
        return;
      }
      m_kit = list;
      for(auto& [file, model] : models)
        m_models[file] = model;
      if(!groundKind.empty())
        m_grounds[groundKind] = ground;
      // a role with no file to read counts as read: the kit has none of it
      for(const std::string& role : rolesOf(m_backdrop, m_clearing))
        if(m_kit->of(role).empty())
          m_roles.insert(role);
      for(const std::string& note : notes)
        LOGW("Plants: %s\n", note.c_str());
      if(!notes.empty())
        m_info.error = notes.front();
      m_info.readMs = ms;
      // every role it plants is read now, or this reads the rest
      const std::set<std::string> roles = rolesOf(m_backdrop, m_clearing);
      bool                        all   = true;
      for(const std::string& role : roles)
        for(const plants::KitPlant* plant : m_kit->of(role))
          all = all && m_models.contains(plant->file);
      if(all) {
        m_roles.insert(roles.begin(), roles.end());
        m_base.reset();  // made again of them
      }
      if(!m_wanted)
        return;
      read();
      planPlanet();
      plant();
      if(m_stateChanged)
        m_stateChanged();
    });
  });
}

void Plants::planPlanet() {
  if(!m_wanted || !m_backdrop.isPlanet() || !m_base) {
    if(m_planetPlan.plan) {
      m_planetPlan = {};
      if(m_stateChanged)
        m_stateChanged();
    }
    return;
  }
  // how many variants the kit has of each role, and its trees as a canopy is made of them (the old
  // plantPlanet): kept while it is the same garden and density, so the planet isn't streamed again for nothing
  if(m_planetPlan.plan && m_planFor == m_base && m_planDensity == m_backdrop.density)
    return;
  m_planFor     = m_base;
  m_planDensity = m_backdrop.density;
  std::array<uint32_t, plants::kStandingRoles.size()> variants{};
  plants::Canopy                                      canopy{.density = m_backdrop.density};
  bool                                                anyCanopy = false;
  for(size_t r = 0; r < plants::kStandingRoles.size(); r++) {
    const std::string role(plants::kStandingRoles[r]);
    const auto*       of = m_base->variantsOf(role, std::string(plants::drawnAs(role)));
    if(!of)
      continue;
    variants[r] = uint32_t(of->size());
    for(const plants::Garden::Variant& v : *of) {
      canopy.height[r] += v.height / float(of->size());
      canopy.crown[r] += v.halfWidth / float(of->size());
    }
    anyCanopy = anyCanopy || (plants::isTree(role) && canopy.height[r] > 0.0F);
  }
  const double density = m_backdrop.density;
  auto         plan    = std::make_shared<world::ChunkPlan>();
  if(anyCanopy)
    plan->lift = [canopy](const world::World& w, const world::Quad& q) { return plants::canopyLift(w, q, canopy); };
  plan->extra = [variants, density](const world::World& w, const world::Quad& q,
                                    const world::ChunkMesh& ground) -> std::shared_ptr<const world::ChunkExtra> {
    auto out    = std::make_shared<PlanetPlants>();
    out->stands = plants::standing(w, q, ground.centre, variants, density, &ground);
    out->round  = kRoundShare * world::width(w, q);
    for(const plants::Stand& s : out->stands)
      for(const glm::mat4& place : s.places)
        out->round = std::max(out->round, double(glm::length(glm::vec3(place[3]))));
    if(out->stands.empty())
      return nullptr;
    return out;
  };
  m_planetPlan = {.plan = std::move(plan), .planted = true, .canopied = anyCanopy};
  if(m_stateChanged)
    m_stateChanged();
}

void Plants::eyeAt(const glm::dvec3& eye, const glm::dvec3& figures) {
  m_eye     = eye;
  m_figures = figures;
  if(!m_wanted || !m_base)
    return;
  // laid again once the eye has gone far enough: a tile is two metres at the least; a planet's plants are
  // shown again by their quads' distance
  const double again = m_backdrop.isPlanet() ? std::min(kPlanetRetile, kPlantsAgain * kPlantsNear) : kLandRetile;
  if(glm::distance(eye, m_askedEye) >= again)
    plant();
}

void Plants::planetCut(std::shared_ptr<const PlanetCut> cut, uint64_t planet) {
  if(cut == m_planetCut && planet == m_planet)
    return;
  m_planetCut = std::move(cut);
  m_planet    = planet;
  if(m_wanted && m_backdrop.isPlanet())
    plant();
}

void Plants::standing(std::shared_ptr<const scene::RenderScene>              scene,
                      std::function<bool(uint32_t prop, uint32_t modelPart)> skinned,
                      const std::map<uint32_t, scene::Bounds>&               bounds,
                      float                                                  floor) {
  if(!m_wanted)
    return;
  if(m_standingFor && sameBounds(*m_standingFor, bounds))
    return;
  m_standingFor        = bounds;
  const uint64_t asked = ++m_standingAsked;
  m_stillness.after(kStandStill, [this, scene = std::move(scene), skinned = std::move(skinned), asked, floor] {
    m_planter.post([this, scene, skinned, asked, floor] {
      const auto started = Clock::now();
      auto       grid    = std::make_shared<const plants::Standing>(standingOf(*scene, floor, skinned));
      if(const double ms = msSince(started); ms >= kSlowMs)
        LOGI("Plants: what stands in the scene measured in %.0f ms\n", ms);
      m_toUi([this, grid, asked] {
        if(asked != m_standingAsked || (m_standingGrid && *m_standingGrid == *grid))
          return;
        m_standingGrid = grid;
        // the land level as far as it reaches; planted round it again (and read again where the land's
        // roles are others for it, which they aren't)
        m_clearing = plants::levelFor(*grid);
        if(m_wanted)
          plant();
      });
    });
  });
}

void Plants::plant() {
  read();  // (the garden of the roles asked, if read)
  if(!m_wanted || !m_base)
    return;
  if(m_info.stand != Info::Stand::Ready && m_info.stand != Info::Stand::Planting) {
    m_info.stand = Info::Stand::Planting;
    if(m_stateChanged)
      m_stateChanged();
  }
  Ask ask{.backdrop  = m_backdrop,
          .base      = m_base,
          .standing  = m_standingGrid,
          .clearing  = m_clearing,
          .eye       = m_eye,
          .figures   = m_figures,
          .planetCut = m_planetCut,
          .planet    = m_planet};
  if(!m_backdrop.isPlanet()) {
    if(const auto found = m_grounds.find(groundKindOf(m_backdrop.kind)); found != m_grounds.end())
      ask.ground = found->second;
    if(m_kit)
      if(const auto found = m_kit->ground.find(groundKindOf(m_backdrop.kind)); found != m_kit->ground.end())
        ask.kitGround = found->second;
  }
  m_askedEye           = m_eye;
  const uint64_t asked = ++m_asked;
  m_planter.post([this, ask = std::move(ask), asked] { planting(ask, asked); });
}

void Plants::planting(const Ask& ask, uint64_t asked) {
  if(m_asked.load() != asked)
    return;  // another is asked for, with what this one would see
  const auto started      = Clock::now();
  Made&      made         = *m_made;
  auto       cut          = std::make_shared<PlantsCut>();
  const bool planet       = ask.backdrop.isPlanet();
  cut->land               = !planet;
  cut->planet             = planet ? ask.planet : 0;
  const plants::Land land = plants::landOf(ask.backdrop, ask.clearing);

  // the garden drawn: the kit's models, and the tiles of the grass and its drifts for these covers
  std::vector<plants::Cover>    covers;
  std::vector<plants::TileKind> kinds;
  int                           seed = ask.backdrop.seed;
  const world::World*           w    = planet && ask.planetCut ? ask.planetCut->world.get() : nullptr;
  if(planet) {
    if(!w)
      return;  // planted once its first cut is
    seed  = w->spec.seed;
    kinds = plants::tileKinds(*w, ask.backdrop.density);
    for(const plants::TileKind& kind : kinds)
      covers.push_back(kind.cover);
  } else {
    for(const plants::Cover& cover : plants::grassCovers(land))
      covers.push_back(cover);
    for(const plants::Cover& cover : plants::drifts(land).covers)
      covers.push_back(cover);
  }
  if(made.base != ask.base || made.covers != covers || made.seed != seed || !made.garden) {
    auto garden = std::make_shared<plants::Garden>(*ask.base);
    for(const plants::Cover& cover : covers)
      plants::addTile(*garden, cover, seed);
    made.base   = ask.base;
    made.covers = covers;
    made.seed   = seed;
    made.garden = std::move(garden);
    made.kinds  = kinds;
  }
  const plants::Garden& garden       = *made.garden;
  cut->garden                        = made.garden;
  std::vector<scene::Placement>& out = cut->placements;

  // a tile of the garden's where it lies
  const auto lay = [&](size_t tile, const glm::mat4& place, bool shadowless) {
    if(tile >= garden.tiles.size())
      return;
    for(const uint32_t part : garden.tiles[tile].parts)
      out.push_back({.part = part, .toWorld = place, .shadowless = shadowless});
    if(!garden.tiles[tile].parts.empty())
      cut->plants += garden.tiles[tile].plants;
  };

  if(!planet) {
    // the land's ground: its mesh for its shape, its colours the kit's tints by its drier drifts and woods
    // (its shape is its kind's, its seed's, its hills' and its clearing's: the rest plants on it)
    plants::Land shape{.kind = land.kind, .seed = land.seed, .relief = land.relief, .clearing = land.clearing};
    if(made.groundFor != shape || made.groundMaps != ask.ground || !(made.groundOf == ask.kitGround)) {
      made.groundFor                     = shape;
      made.groundMaps                    = ask.ground;
      made.groundOf                      = ask.kitGround;
      const plants::KitGround& kitGround = ask.kitGround;
      const plants::Terrain    t         = plants::terrain(land, kitGround.tile);
      auto                     g         = std::make_shared<PlantsCut::Ground>();
      scene::Vertices          v;
      v.positions           = t.positions;
      v.normals             = t.normals;
      v.texCoords           = t.uvs;
      const glm::vec3 woods = kitGround.tintWoods.x >= 0.0F ? kitGround.tintWoods : kitGround.tint * kWoodsDarker;
      v.colors.reserve(t.shades.size());
      for(size_t i = 0; i < t.shades.size(); i++)
        v.colors.push_back(scene::packColor(glm::vec4(glm::mix(glm::mix(kitGround.tint, kitGround.tintDry, t.shades[i]),
                                                               woods, i < t.woods.size() ? t.woods[i] : 0.0F),
                                                      1.0F)));
      g->vertices = std::make_shared<const scene::Vertices>(std::move(v));
      g->indices  = scene::SharedVector<uint32_t>(t.indices);
      if(ask.ground) {
        g->material = ask.ground->material;
        g->images   = ask.ground->images();
      } else {
        g->material.name      = "Backdrop ground";
        g->material.metallic  = 0.0f;
        g->material.roughness = 1.0f;
      }
      g->albedo   = kitGround.albedo.x >= 0.0F ? kitGround.albedo : kLandAlbedo;
      made.ground = std::move(g);
    }
    cut->ground = made.ground;
    // the layers: each variant's places, none where something of the scene is over the ground
    if(made.layersFor != land || made.layersOf != made.garden || made.layersBy != ask.standing) {
      made.layersFor = land;
      made.layersOf  = made.garden;
      made.layersBy  = ask.standing;
      made.layers.clear();
      made.layerPlants                     = 0;
      const std::vector<plants::Layer> all = plants::layers(land);
      for(uint32_t i = 0; i < all.size(); i++) {
        const auto* variants = garden.variantsOf(all[i].role);
        if(!variants)
          continue;
        std::vector<std::vector<glm::mat4>> placed = plants::scatter(land, all[i], i, uint32_t(variants->size()));
        for(size_t v = 0; v < placed.size(); v++) {
          if(ask.standing)
            placed[v] = plants::clearOf(*ask.standing, std::move(placed[v]), plants::kCrownShare * (*variants)[v].halfWidth);
          for(const glm::mat4& place : placed[v])
            placeVariant(garden, (*variants)[v], place, made.layers);
          made.layerPlants += placed[v].size();
        }
      }
    }
    out.insert(out.end(), made.layers.begin(), made.layers.end());
    cut->plants += made.layerPlants;
    // the grass and its drifts round the figures and the eye, none where something of the scene covers the
    // ground (a floor, a slab, a road)
    const float above = std::max(float(ask.eye.y) - plants::groundAt(land, float(ask.eye.x), float(ask.eye.z)), 0.0F);
    const std::array<plants::Focus, 2> foci{plants::Focus(float(ask.figures.x), 0.0F, float(ask.figures.z)),
                                            plants::Focus(float(ask.eye.x), above, float(ask.eye.z))};
    const auto                         grass       = plants::grassTiles(land, foci, made.grassWas, ask.standing.get());
    const auto                         grassCovers = plants::grassCovers(land);
    for(const plants::Tile& tile : grass) {
      if(ask.standing && plants::tileTaken(*ask.standing, grassCovers[tile.level].tile, tile.x, tile.z, plants::kTileTaken))
        continue;
      const plants::Place at =
          plants::tilePlace(land, grassCovers[tile.level].tile, tile.x, tile.z, grassCovers[tile.level].sink);
      lay(tile.level, glm::translate(glm::mat4(1.0f), at.position) * glm::mat4_cast(at.rotation), false);
    }
    made.grassWas          = grass;
    const auto driftCovers = plants::drifts(land).covers;
    for(const plants::Tile& tile : plants::driftTiles(land, foci)) {
      if(ask.standing && plants::tileTaken(*ask.standing, driftCovers[tile.level].tile, tile.x, tile.z, plants::kDriftTaken))
        continue;
      const plants::Place at =
          plants::tilePlace(land, driftCovers[tile.level].tile, tile.x, tile.z, driftCovers[tile.level].sink);
      lay(plants::kGrassLevels + tile.level, glm::translate(glm::mat4(1.0f), at.position) * glm::mat4_cast(at.rotation), false);
    }
  } else {
    // a planet's quads: each one's plants shown by their distance from the eye, again once the eye has gone
    // far enough from where they were (none where something of the scene is over the ground)
    if(made.shownOf != made.garden || made.shownBy != ask.standing) {
      made.shown.clear();
      made.shownOf = made.garden;
      made.shownBy = ask.standing;
    }
    std::map<world::Quad, Made::Shown> shown;
    for(const world::Chunk& chunk : ask.planetCut->chunks) {
      if(!chunk.extra)
        continue;
      const auto* on = dynamic_cast<const PlanetPlants*>(chunk.extra.get());
      if(!on)
        continue;
      const glm::dvec3 middle = chunk.ground.centre;
      const double     away   = std::max(glm::distance(ask.eye, middle) - on->round, 0.0);
      Made::Shown      s;
      if(const auto was = made.shown.find(chunk.quad);
         was != made.shown.end() && was->second.extra == chunk.extra
         && glm::distance(ask.eye, was->second.from) < kPlantsAgain * std::max(away, kPlantsNear))
        s = std::move(was->second);
      else {
        s.extra = chunk.extra;
        s.from  = ask.eye;
        for(const plants::Stand& stand : on->stands) {
          const std::string role(plants::kStandingRoles[stand.role]);
          const auto*       variants = garden.variantsOf(role, std::string(plants::drawnAs(role)));
          if(!variants || stand.variant >= variants->size())
            continue;
          const plants::Garden::Variant& v = (*variants)[stand.variant];
          // those seen from as near as the quad: the furthest seen first
          const size_t none =
              size_t(std::ranges::partition_point(stand.reach, [&](float reach) { return double(reach) > away; })
                     - stand.reach.begin());
          for(size_t i = 0; i < none; i++) {
            const glm::dvec3 at    = middle + glm::dvec3(stand.places[i][3]);
            const double     off   = glm::distance(ask.eye, at);
            const double     grown = double(plants::grownAt(off, double(stand.reach[i])));
            const uint8_t    steps = plantSteps(stand.reach[i]);
            const auto       step  = uint8_t(std::ceil(grown * double(steps)));
            if(step == 0)
              continue;
            if(ask.standing && std::abs(at.y) < kNearFloorTimes * plants::kOverhead
               && ask.standing->over(float(at.x), float(at.z),
                                     plants::kCrownShare * v.halfWidth * glm::length(glm::vec3(stand.places[i][0]))))
              continue;
            glm::mat4 place = glm::translate(glm::mat4(1.0f), glm::vec3(middle)) * stand.places[i];
            if(step < steps)
              place = glm::scale(place, glm::vec3(float(step) / float(steps)));
            placeVariant(garden, v, place, s.placements);
            s.plants++;
          }
        }
      }
      out.insert(out.end(), s.placements.begin(), s.placements.end());
      cut->plants += s.plants;
      shown.emplace(chunk.quad, std::move(s));
    }
    made.shown = std::move(shown);
    // the grass and its drifts round the figures and the eye, as a meadow's; shadowless unless asked
    if(made.planetWasOf.get() != w) {
      made.planetWas   = {};
      made.planetWasOf = ask.planetCut->world;
    }
    const std::array<glm::dvec3, 2> foci{glm::dvec3(0.0), ask.eye};
    for(const plants::GrassTile& tile : plants::grassTiles(*w, foci, made.kinds, made.planetWas, ask.backdrop.size)) {
      if(tile.kind >= made.kinds.size())
        continue;
      const plants::GrassPlace place = plants::grassPlace(*w, tile, made.kinds[tile.kind]);
      if(place.level < plants::kGrassLevel)
        continue;  // too steep for grass
      if(const float half = kTileMiddleShare * made.kinds[tile.kind].cover.tile;
         ask.standing && std::abs(place.position.y) < kNearFloorTimes * plants::kOverhead
         && ask.standing->covered(float(place.position.x) - half, float(place.position.z) - half,
                                  float(place.position.x) + half, float(place.position.z) + half)
                >= plants::kTileTaken)
        continue;
      lay(tile.kind,
          glm::translate(glm::mat4(1.0f), glm::vec3(place.position)) * glm::mat4_cast(place.rotation)
              * glm::scale(glm::mat4(1.0f), place.scale),
          true);
    }
  }
  const double ms = msSince(started);
  m_toUi([this, cut = std::shared_ptr<const PlantsCut>(std::move(cut)), ms] {
    if(!m_wanted || cut->land == m_backdrop.isPlanet())
      return;  // of a backdrop no longer asked for
    m_cut = cut;
    ++m_cutVersion;
    m_info.stand      = Info::Stand::Ready;
    m_info.plants     = cut->plants;
    m_info.instances  = cut->placements.size();
    m_info.plantMs    = ms;
    m_info.meshBytes  = cut->garden ? cut->garden->meshBytes() : 0;
    m_info.imageBytes = cut->garden ? cut->garden->imageBytes() : 0;
    if(m_cutChanged)
      m_cutChanged();
    if(m_stateChanged)
      m_stateChanged();
  });
}

void Plants::addTo(scene::RenderScene& scene, float floor, uint64_t planet) {
  m_drawnVersion = m_cutVersion;
  if(!m_cut || !m_cut->garden || m_cut->planet != planet || m_cut->land != (planet == 0))
    return;
  const PlantsCut&      cut    = *m_cut;
  const plants::Garden& garden = *cut.garden;
  const auto            images = uint32_t(scene.images.size()), materials = uint32_t(scene.materials.size());
  const auto            sets = uint32_t(scene.vertices.size()), parts = uint32_t(scene.parts.size());
  scene.images.insert(scene.images.end(), garden.images.begin(), garden.images.end());
  for(scene::Material m : garden.materials) {
    for(scene::TextureRef* texture : m.textures())
      if(texture->image)
        *texture->image += images;
    scene.materials.push_back(std::move(m));
  }
  for(const auto& set : garden.sets)
    scene.vertices.share(set);
  scene.parts.reserve(scene.parts.size() + garden.parts.size());
  for(scene::Part part : garden.parts) {
    part.vertices += sets;
    part.material += materials;
    scene.parts.push_back(std::move(part));
  }
  const glm::vec3 lift(0.0f, floor, 0.0f);
  scene.placements.reserve(scene.placements.size() + cut.placements.size() + 1);
  for(scene::Placement placed : cut.placements) {
    placed.part += parts;
    placed.toWorld[3] += glm::vec4(lift, 0.0f);
    scene.placements.push_back(placed);
  }
  // the land's own ground, and what the renderer is told of it: the floor gives way to it
  if(cut.ground && cut.ground->vertices) {
    const PlantsCut::Ground& g     = *cut.ground;
    const auto               first = uint32_t(scene.images.size());
    scene.images.insert(scene.images.end(), g.images.begin(), g.images.end());
    scene::Material material = g.material;
    for(scene::TextureRef* texture : material.textures())
      if(texture->image)
        *texture->image += first;
    const auto m = uint32_t(scene.materials.size());
    scene.materials.push_back(std::move(material));
    const auto set = uint32_t(scene.vertices.size());
    scene.vertices.share(g.vertices);
    const auto part = uint32_t(scene.parts.size());
    scene.parts.push_back({.vertices = set, .indices = g.indices, .material = m});
    scene.placements.push_back({.part = part, .toWorld = glm::translate(glm::mat4(1.0f), lift)});
    if(!scene.world) {
      auto draw    = std::make_shared<scene::WorldDraw>();
      draw->floor  = double(floor);
      draw->albedo = g.albedo;
      draw->land   = true;
      draw->reach  = double(plants::kLandsEnd);
      scene.world  = std::move(draw);
    }
  }
}

}  // namespace detail

// ---- the session's ---------------------------------------------------------------------------------

namespace {

/// What of `version`'s props a skin poses: a figure, what it wears (what stands is measured without them)
std::function<bool(uint32_t, uint32_t)> skinnedOf(std::shared_ptr<const doc::Scene> version) {
  return [version = std::move(version)](uint32_t prop, uint32_t modelPart) {
    const doc::Prop* p = version->find(prop);
    if(!p || !p->model || modelPart >= p->model->parts.size())
      return false;
    const scene::Model& m   = *p->model;
    const uint32_t      set = m.parts[modelPart].vertices;
    return set < m.vertices.size() && m.vertices[set].skin.has_value();
  };
}

}  // namespace

void Session::setKitFolder(std::filesystem::path folder) {
  m_kitFolder = std::move(folder);
  if(m_plants)
    m_plants->setKitFolder(m_kitFolder);
  plantsWanted();
}

void Session::kitChanged() {
  if(m_plants)
    m_plants->kitChanged();
  plantsWanted();
}

PlantsInfo Session::plants() const {
  return m_plants ? m_plants->info() : PlantsInfo{};
}

void Session::plantsWanted() {
  const scene::Backdrop& backdrop = m_doc.stage.backdrop;
  const bool             planted  = backdrop.kind != scene::Backdrop::Kind::None;
  if(!m_plants) {
    if(!planted)
      return;  // made the first time something planted is asked for
    m_plants = std::make_unique<detail::Plants>(
        m_toUi, [this] { drawScene(); },
        [this] {
          // the planet's quads are made with the plants' plan, as it is now
          if(m_planet && m_planet->asked()) {
            const auto& plan = m_plants->planetPlan();
            m_planet->plant(plan.plan, plan.planted, plan.canopied);
          }
          if(m_plantsListener)
            m_plantsListener();
        });
    m_plants->setKitFolder(m_kitFolder);
  }
  m_plants->want(backdrop);
  if(m_planet && m_planet->asked()) {
    const auto& plan = m_plants->planetPlan();
    m_planet->plant(plan.plan, plan.planted, plan.canopied);
    m_plants->planetCut(m_planet->cut(), m_planet->cut() ? m_planet->cut()->planet : 0);
  }
  plantsFollow();
}

bool Session::plantsStale() const {
  return m_plants && m_plants->stale();
}

void Session::plantsFollow() {
  if(!m_plants)
    return;
  const bool  planet = m_planet && m_planet->asked();
  const float floor  = planet ? m_planet->floor() : m_landFloor;
  // the figures stand where the scene's middle is, on its floor (a planet's at its site, the origin)
  glm::dvec3 figures(0.0);
  if(!planet && !m_propBounds.empty()) {
    scene::Bounds all;
    for(const auto& [id, drawn] : m_propBounds) {
      all.add(drawn.min);
      all.add(drawn.max);
    }
    figures = glm::dvec3(all.center().x, 0.0, all.center().z);
  }
  m_plants->eyeAt(glm::dvec3(m_doc.stage.view.eye) - glm::dvec3(0.0, double(floor), 0.0), figures);
}

void Session::addPlants(const std::shared_ptr<scene::RenderScene>& scene,
                        const scene::Bounds&                       bounds,
                        const std::shared_ptr<const doc::Scene>&   version) {
  if(!m_plants)
    return;
  const bool planet = m_planet && m_planet->asked();
  float      floor  = 0.0f;
  uint64_t   of     = 0;
  if(planet) {
    floor = m_planet->floor();
    of    = m_planet->cut() ? m_planet->cut()->planet : ~uint64_t(0);
  } else {
    // the land's floor, taken again when other props draw: not as they pose, play or are dragged (as the
    // planet's, the old autoGround)
    std::vector<uint32_t> props;
    props.reserve(m_propBounds.size());
    for(const auto& [id, drawn] : m_propBounds)
      props.push_back(id);
    if(m_landFloorFor != props) {
      m_landFloorFor = props;
      m_landFloor    = bounds.empty() ? 0.0f : bounds.min.y;
    }
    floor = m_landFloor;
  }
  // (what stands is measured before the plants are in the scene: they are no prop's)
  m_plants->standing(scene, skinnedOf(version), m_propBounds, floor);
  m_plants->addTo(*scene, floor, of);
}

}  // namespace fv::session
