// The backdrop's planet (session_world.hpp): the session's World tab, its planet made on a worker of its
// own, its ground streamed for the eye and drawn with the document's scene, its map and its Go to.

#include "engine/session/session.hpp"
#include "engine/session/session_plants.hpp"
#include "engine/session/session_world.hpp"

#include "engine/scene/camera.hpp"
#include "engine/scene/world_draw.hpp"
#include "engine/world/base_map.hpp"
#include "engine/world/parallel.hpp"

#include <nvutils/logger.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>

namespace fv::session {

namespace {

using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point from) {
  return std::chrono::duration<double, std::milli>(Clock::now() - from).count();
}

double secondsNow() {
  return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}

/// A planet's lakes and rivers: clear, as smooth as still water, of water's index
constexpr float kWaterRoughness = 0.02f;
constexpr float kWaterIor       = 1.33f;
/// Measuring what stands takes this long or more, ms: said in the log
constexpr double kStandingSlowMs = 20.0;

/// The clearing a planet of radius `radius` metres is levelled to when `clearing` is asked (world::make's,
/// withClearing's)
double levelledOn(const world::World& w, double clearing) {
  return std::clamp(clearing, world::kClearing, world::mostLevel(w.spec.radius));
}

/// Whether the props' bounds are where they were
bool sameBounds(const std::map<uint32_t, scene::Bounds>& a, const std::map<uint32_t, scene::Bounds>& b) {
  return std::ranges::equal(a, b, [](const auto& x, const auto& y) {
    return x.first == y.first && x.second.min == y.second.min && x.second.max == y.second.max;
  });
}

/// What of `version`'s props a skin poses: a figure, what it wears (world::standingReach leaves them out)
world::SkinnedPart skinnedIn(std::shared_ptr<const doc::Scene> version) {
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

namespace detail {

Planet::Planet(ToUi toUi, std::function<void(const PlanetMade&)> made, std::function<void()> cut)
    : m_toUi(std::move(toUi))
    , m_made(std::move(made))
    , m_cutChanged(std::move(cut)) {
  // what it makes yields to the frames and the UI, as the loaders' work does
  m_maker.post([] { core::lowerThisThreadsPriority(); });
  m_asker.post([] { core::lowerThisThreadsPriority(); });
}

Planet::~Planet() {
  stop();
}

void Planet::stop() {
  ++m_generation;  // a job under way is nobody's now
  if(m_stop)
    m_stop->store(true);
  if(m_mapStop)
    m_mapStop->store(true);
  m_stillness.stop();
  wake();
  m_asker.stop();
  m_maker.stop();
}

void Planet::wake() {
  // (the generation or the eye changed before: a job about to wait sees it, one waiting is woken)
  {
    std::scoped_lock lock(m_eye->mutex);
  }
  m_eye->wake.notify_all();
}

scene::Material Planet::groundMaterial() {
  scene::Material m;
  m.name      = "Planet ground";
  m.metallic  = 0.0f;
  m.roughness = 1.0f;
  return m;
}

scene::Material Planet::waterMaterial() {
  // no opacity of its own: a shadow ray and a pick pass through it, and the path tracer takes a hit of it
  // as the water's surface (world_sea.h), what is under it charged the water's extinction
  scene::Material m;
  m.name      = "Planet water";
  m.alpha     = scene::Material::Alpha::Blend;
  m.baseColor = glm::vec4(1.0f, 1.0f, 1.0f, 0.0f);
  m.metallic  = 0.0f;
  m.roughness = kWaterRoughness;
  m.ior       = kWaterIor;
  return m;
}

void Planet::drop() {
  if(!m_key && !m_cut)
    return;
  m_key.reset();
  const uint64_t generation = ++m_generation;
  wake();
  if(m_stop)
    m_stop->store(true);
  m_stop.reset();
  m_world.reset();
  m_file.reset();
  m_stillness.cancel();
  if(m_cut) {
    m_cut.reset();
    ++m_cutVersion;  // drawn again without it
  }
  // what the worker holds of it goes too: the chunks it made and the planet they are of, its base map
  m_maker.post([this, generation] {
    if(m_generation.load() == generation)
      m_stream.reset();
  });
}

void Planet::want(const scene::Backdrop& backdrop, double clearing, const std::filesystem::path& planets) {
  if(!backdrop.isPlanet()) {
    drop();
    return;
  }
  // a planet file's land is the file's: its seed, radius, sea and hills come back into the backdrop once
  // read, and make nothing again
  const bool own = backdrop.planet.empty();
  const Key  key{.planet   = backdrop.planet,
                 .seed     = own ? backdrop.seed : 0,
                 .radiusKm = own ? backdrop.radiusKm : 0.0,
                 .sea      = own ? backdrop.sea : 0.0,
                 .relief   = own ? backdrop.relief : 0.0};
  m_clearing = clearing;
  m_clearingAsked.store(clearing);
  if(m_key == key) {
    // the same planet, level another distance round the figures: its quads made again, nothing else. One
    // being made is levelled so once it is (the make reads the clearing asked, and the UI levels again
    // what comes of it when another was asked meanwhile).
    if(m_world) {
      const double level = levelledOn(*m_world, clearing);
      if(level != m_world->spec.clearing) {
        m_world = std::make_shared<const world::World>(world::withClearing(*m_world, level));
        restream(m_world);
      }
    }
    return;
  }
  m_key = key;
  make(backdrop, planets);
}

void Planet::make(const scene::Backdrop& backdrop, const std::filesystem::path& planets) {
  // another planet: the one being made is nobody's, and the cut drawn stays until the new one's is whole
  m_world.reset();
  m_file.reset();
  if(m_stop)
    m_stop->store(true);
  m_stop                    = std::make_shared<std::atomic<bool>>(false);
  const uint64_t generation = ++m_generation;
  const uint64_t planet     = ++m_asking;
  wake();
  m_maker.post([this, backdrop, planets, generation, planet, stop = m_stop] {
    if(m_generation.load() != generation)
      return;
    m_stream.reset();  // the last planet's ground and its base map: the UI keeps what it draws of it
    const auto started = Clock::now();
    PlanetMade made;
    // a planet an author made: its numbers and what it puts on the land; one that can't be read, the
    // seed's own, said
    scene::Backdrop                        asked = backdrop;
    std::shared_ptr<const world::Features> placed;
    if(!backdrop.planet.empty()) {
      if(auto file = world::readPlanetFile(planets, backdrop.planet)) {
        asked     = world::withFile(backdrop, *file);
        placed    = std::make_shared<const world::Features>(file->features);
        made.file = std::make_shared<const world::PlanetFile>(std::move(*file));
      } else
        made.error = file.error();
    }
    world::World baked = world::make(world::planetSpec(asked, std::move(placed), m_clearingAsked.load()), {.stop = stop.get()});
    if(stop->load() || m_generation.load() != generation)
      return;  // of a planet nobody waits for now
    // level as far as the scene asks by now (its props measured while the base map was baked)
    if(const double level = levelledOn(baked, m_clearingAsked.load()); level != baked.spec.clearing)
      baked = world::withClearing(baked, level);
    // planted as asked by now (the UI plants it again when that changes meanwhile)
    const Planting planting = plantingAsked();
    baked.planted           = planting.planted;
    baked.canopied          = planting.canopied;
    auto w                  = std::make_shared<const world::World>(std::move(baked));
    made.ms                 = msSince(started);
    made.world              = w;
    LOGI("Planet: made in %.0f ms (%.0f km in radius, %u map cells a face, %u lakes, %zu river pieces)\n", made.ms,
         w->spec.radius / 1000.0, w->base ? w->base->grid.cells() : 0u, w->base ? w->base->lakes : 0u,
         w->base ? w->base->pieces.size() : size_t(0));
    m_toUi([this, made, generation, planting] {
      if(m_generation.load() != generation)
        return;
      m_world = made.world;
      m_file  = made.file;
      // planted otherwise in the meantime: streamed so
      if(planting.planted != m_planted || planting.canopied != m_canopied || planting.plan != m_plan) {
        m_world = std::make_shared<const world::World>(plantedAs(*m_world));
        restream(m_world);
      }
      // asked to be level another distance in the meantime: its quads made so
      if(const double level = levelledOn(*m_world, m_clearing); level != m_world->spec.clearing) {
        m_world = std::make_shared<const world::World>(world::withClearing(*m_world, level));
        restream(m_world);
      }
      if(m_made)
        m_made(made);
    });
    m_stream           = std::make_shared<world::Stream>(w);
    m_streamPlan       = planting.plan;
    m_streamGeneration = generation;
    m_streamPlanet     = planet;
    follow(generation);
  });
}

Planet::Planting Planet::plantingAsked() const {
  std::scoped_lock lock(m_plantingMutex);
  return m_planting;
}

void Planet::readFileAgain(const scene::Backdrop& backdrop, const std::filesystem::path& planets) {
  // being made, it is being read; failed, it is the seed's own until the file reads
  if(!m_key || m_key->planet.empty() || !m_world)
    return;
  const uint64_t asking = m_asking;
  m_asker.post([this, backdrop, planets, asking, was = m_file] {
    auto file = world::readPlanetFile(planets, backdrop.planet);
    // one that can't be read now leaves the planet that stands; one that says what it said, too
    if(!file || (was && *file == *was))
      return;
    LOGI("Planet: %s's file changed: the planet is made again\n", backdrop.planet.c_str());
    m_toUi([this, backdrop, planets, asking] {
      if(m_asking == asking && m_key && m_key->planet == backdrop.planet)
        make(backdrop, planets);
    });
  });
}

void Planet::restream(std::shared_ptr<const world::World> w) {
  // the streaming under way is of the planet levelled otherwise: it stops, and its cuts are nobody's (the one
  // drawn stays until the new one is whole)
  const uint64_t generation = ++m_generation;
  const uint64_t planet     = m_asking;
  wake();
  m_maker.post([this, w = std::move(w), generation, planet, plan = plantingAsked().plan] {
    if(m_generation.load() != generation)
      return;
    m_stream           = std::make_shared<world::Stream>(w);
    m_streamPlan       = plan;
    m_streamGeneration = generation;
    m_streamPlanet     = planet;
    follow(generation);
  });
}

world::World Planet::plantedAs(world::World w) const {
  w.planted  = m_planted;
  w.canopied = m_canopied;
  return w;
}

void Planet::plant(std::shared_ptr<const world::ChunkPlan> plan, bool planted, bool canopied) {
  if(plan == m_plan && planted == m_planted && canopied == m_canopied)
    return;
  m_plan     = std::move(plan);
  m_planted  = planted;
  m_canopied = canopied;
  {
    // (what a planet being made reads once it is baked)
    std::scoped_lock lock(m_plantingMutex);
    m_planting = {.plan = m_plan, .planted = planted, .canopied = canopied};
  }
  // the planet standing, planted so: its quads made again, the cut drawn staying until the new one is whole
  if(m_world) {
    m_world = std::make_shared<const world::World>(plantedAs(*m_world));
    restream(m_world);
  }
}

void Planet::eyeAt(const glm::dvec3& eye) {
  {
    std::scoped_lock lock(m_eye->mutex);
    if(m_eye->at == eye)
      return;
    m_eye->at = eye;
    ++m_eye->version;
  }
  m_eye->wake.notify_all();
  if(m_world)
    startFollowing();
}

void Planet::startFollowing() {
  {
    std::scoped_lock lock(m_eye->mutex);
    if(m_eye->following)
      return;  // it sees the newer eye between its batches
    m_eye->following = true;
  }
  const uint64_t generation = m_generation.load();
  m_maker.post([this, generation] { follow(generation); });
}

void Planet::follow(uint64_t generation) {
  const auto done = [&] {
    std::scoped_lock lock(m_eye->mutex);
    m_eye->following = false;
  };
  if(!m_stream || m_streamGeneration != generation || m_generation.load() != generation) {
    done();
    return;
  }
  {
    std::scoped_lock lock(m_eye->mutex);
    m_eye->following = true;
  }
  world::Stream& stream   = *m_stream;
  const auto     started  = Clock::now();
  bool           told     = !stream.shown().empty();  // the first cut's time, said once
  uint64_t       seen     = ~uint64_t(0);
  auto           followed = Clock::time_point{};
  for(;;) {
    if(m_generation.load() != generation) {
      done();
      return;  // another planet is asked for
    }
    glm::dvec3 eye;
    uint64_t   version = 0;
    {
      std::scoped_lock lock(m_eye->mutex);
      eye     = m_eye->at;
      version = m_eye->version;
    }
    // the eye moved; or it stopped, its speed still in the selection, which dies down a step at a time as
    // the old renderer's every frame did, so the cut comes back to the eye as fine as it stands
    if(version != seen || (stream.moving() && Clock::now() - followed >= kSpeedStep)) {
      stream.follow(eye, secondsNow());
      seen     = version;
      followed = Clock::now();
    }
    std::vector<world::Quad> ask = stream.wanted();
    if(ask.empty()) {
      // nothing wanted: done, unless the eye moved meanwhile or stands with a speed still
      std::unique_lock lock(m_eye->mutex);
      if(m_eye->version != seen)
        continue;
      if(!stream.moving()) {
        m_eye->following = false;
        return;
      }
      m_eye->wake.wait_until(lock, followed + kSpeedStep,
                             [&] { return m_eye->version != seen || m_generation.load() != generation; });
      continue;
    }
    std::vector<world::Chunk> chunks(ask.size());
    world::parallelFor(ask.size(), 1, [&](size_t begin, size_t end) {
      for(size_t i = begin; i < end && m_generation.load() == generation; i++)
        chunks[i] = world::makeChunk(stream.world(), ask[i], m_streamPlan ? *m_streamPlan : world::ChunkPlan{});
    });
    if(m_generation.load() != generation) {
      done();
      return;
    }
    if(stream.land(std::move(chunks))) {
      if(!std::exchange(told, true))
        LOGI("Planet: its first cut of %zu quads made in %.0f ms\n", stream.shown().size(), msSince(started));
      handCut(generation);
    }
  }
}

void Planet::handCut(uint64_t generation) {
  auto cut    = std::make_shared<PlanetCut>();
  cut->world  = m_stream->planet();
  cut->planet = m_streamPlanet;
  cut->chunks.reserve(m_stream->shown().size());
  for(const auto& [quad, chunk] : m_stream->shown()) {
    cut->chunks.push_back(chunk);
    cut->triangles += (chunk.ground.indices.size() + chunk.water.indices.size()) / 3;
    cut->bytes += chunk.bytes();
  }
  m_toUi([this, cut = std::shared_ptr<const PlanetCut>(std::move(cut)), generation] {
    if(m_generation.load() != generation)
      return;
    m_cut = cut;
    ++m_cutVersion;
    if(m_cutChanged)
      m_cutChanged();
  });
}

void Planet::addTo(scene::RenderScene& scene, float lowest, const std::vector<uint32_t>& props) {
  m_drawnVersion = m_cutVersion;
  // the floor, taken again when other props draw: not as they pose, play or are dragged
  if(m_floorFor != props) {
    m_floorFor = props;
    m_floor    = lowest;
  }
  if(!m_cut || m_cut->chunks.empty())
    return;
  const std::shared_ptr<const world::World>& of     = m_cut->world;
  const world::World&                        w      = *of;
  const glm::dvec3                           lift   = glm::dvec3(0.0, double(m_floor), 0.0);
  const auto                                 ground = uint32_t(scene.materials.size());
  scene.materials.push_back(groundMaterial());
  const auto water = uint32_t(scene.materials.size());
  scene.materials.push_back(waterMaterial());
  const auto place = [&](const world::Chunk::Mesh& mesh, uint32_t material) {
    if(!mesh.vertices)
      return;
    const auto set = uint32_t(scene.vertices.size());
    scene.vertices.share(mesh.vertices);
    const auto part = uint32_t(scene.parts.size());
    scene.parts.push_back({.vertices = set, .indices = mesh.indices, .material = material});
    scene.placements.push_back({.part = part, .toWorld = glm::translate(glm::mat4(1.0f), glm::vec3(mesh.centre + lift))});
  };
  for(const world::Chunk& chunk : m_cut->chunks) {
    place(chunk.ground, ground);
    place(chunk.water, water);
  }
  auto draw            = std::make_shared<scene::WorldDraw>();
  draw->centre         = w.frame.centre + lift;
  draw->floor          = double(m_floor);
  draw->radius         = w.spec.radius;
  draw->groundMaterial = ground;
  draw->waterMaterial  = water;
  draw->albedo         = w.albedo;
  draw->waterAt        = [world = of, lift](const glm::dvec3& point) {
    const double level = world::inlandWaterOver(*world, point - lift);
    return level > world::kDry ? level : scene::WorldDraw::kNoWater;
  };
  scene.world = std::move(draw);
}

void Planet::standing(std::shared_ptr<const scene::RenderScene> scene,
                      world::SkinnedPart                        skinned,
                      const std::map<uint32_t, scene::Bounds>&  bounds,
                      std::function<void()>                     stood) {
  // no prop moved since it was last measured, or asked to be: another cut of the ground drawn, a light
  if(m_standingFor && sameBounds(*m_standingFor, bounds))
    return;
  m_standingFor        = bounds;
  const uint64_t asked = ++m_standingAsked;
  const double   floor = double(m_floor);
  // measured once it stands still: a drag, or a play, levels the land once it stops
  m_stillness.after(kStandStill,
                    [this, scene = std::move(scene), skinned = std::move(skinned), asked, floor, stood = std::move(stood)] {
                      m_asker.post([this, scene, skinned, asked, floor, stood] {
                        const auto                  started = Clock::now();
                        const std::optional<double> reach   = world::standingReach(*scene, floor, skinned);
                        if(const double ms = msSince(started); ms >= kStandingSlowMs)
                          LOGI("Planet: what stands in the scene measured in %.0f ms\n", ms);
                        m_toUi([this, reach, asked, stood] {
                          if(asked != m_standingAsked || reach == m_reach)
                            return;  // moved again since, or reaching as far as it did
                          m_reach = reach;
                          stood();
                        });
                      });
                    });
}

void Planet::drawMap(const world::ChartView& view, std::function<void(world::PlanetMap)> done) {
  // the one drawn before stops where it is: its answer would be dropped
  if(m_mapStop)
    m_mapStop->store(true);
  m_mapStop            = std::make_shared<std::atomic<bool>>(false);
  const uint64_t asked = ++m_mapsAsked;
  m_asker.post([this, view, done = std::move(done), asked, stop = m_mapStop, w = m_world, file = m_file] {
    world::PlanetMap map;
    map.view = view;
    if(!w)
      map.error = "no planet stands: World › Backdrop › Planet";
    else {
      const auto started = Clock::now();
      map.rgb            = world::chartImage(*w, view, stop.get());
      if(map.rgb.empty())
        return;  // another was asked for
      map.metres   = world::chartPixel(*w, view);
      map.radiusKm = w->spec.radius / 1000.0;
      map.site     = world::latitudeLongitudeOf(w->frame.site);
      map.marks    = world::mapMarks(*w, file.get());
      LOGI("Planet: a map of %d x %d in %.0f ms\n", view.width, view.height, msSince(started));
    }
    m_toUi([this, map = std::move(map), done, asked]() mutable {
      if(m_mapsAsked == asked)
        done(std::move(map));
    });
  });
}

void Planet::listSpots(std::function<void(std::vector<world::Spot>)> done) {
  // (delivered whatever was asked since: the asker says which planet it asked of)
  m_asker.post([this, done = std::move(done), w = m_world, file = m_file] {
    std::vector<world::Spot> spots;
    if(w) {
      const auto started = Clock::now();
      spots              = world::goToSpots(*w, file ? &file->settlement : nullptr);
      LOGI("Planet: Go to's %zu places in %.0f ms\n", spots.size(), msSince(started));
    }
    m_toUi([spots = std::move(spots), done]() mutable { done(std::move(spots)); });
  });
}

}  // namespace detail

// ---- the session's ---------------------------------------------------------------------------------

void Session::setBackdrop(const scene::Backdrop& backdrop) {
  const scene::Backdrop held = backdrop.held();
  if(held == m_doc.stage.backdrop)
    return;
  m_doc.stage.backdrop = held;
  m_display.setStage(m_doc.stage);
  stageEdited();
  planetWanted();
  plantsWanted();
}

void Session::setPlanetsFolder(std::filesystem::path folder) {
  m_planetsFolder = std::move(folder);
  planetWanted();
}

Session::PlanetInfo Session::planet() const {
  PlanetInfo info;
  if(!m_planet || !m_planet->asked())
    return info;
  info.stand  = m_planet->ready() ? PlanetInfo::Stand::Ready : PlanetInfo::Stand::Making;
  info.makeMs = m_planetMadeMs;
  info.error  = m_planetError;
  if(const auto& w = m_planet->world()) {
    info.made     = m_planet->asking();
    info.radiusKm = w->spec.radius / 1000.0;
    info.levelM   = w->spec.clearing;
    info.site     = world::latitudeLongitudeOf(w->frame.site);
  }
  if(const auto& file = m_planet->file())
    info.name = file->name;
  if(const auto& cut = m_planet->cut()) {
    info.quads     = uint32_t(cut->chunks.size());
    info.triangles = cut->triangles;
    info.meshBytes = cut->bytes;
  }
  return info;
}

void Session::drawPlanetMap(const world::ChartView& view, std::function<void(world::PlanetMap)> done) {
  if(m_planet)
    m_planet->drawMap(view, std::move(done));
}

void Session::listPlanetSpots(std::function<void(std::vector<world::Spot>)> done) {
  if(m_planet)
    m_planet->listSpots(std::move(done));
}

void Session::goToSpot(const world::Spot& spot) {
  if(!m_planet || !m_planet->world())
    return;
  const world::View view  = world::goToView(*m_planet->world(), spot);
  const glm::dvec3  floor = glm::dvec3(0.0, double(m_planet->floor()), 0.0);
  scene::CameraView to    = m_camera.view();
  to.eye                  = glm::vec3(view.eye + floor);
  to.target               = glm::vec3(view.target + floor);
  // leaning so its horizon is the planet's there, level: the roll of a camera whose up is the planet's
  // (as scene::viewThrough reads a camera's, cameraToWorld's the other way)
  const glm::vec3 forward = glm::normalize(to.target - to.eye);
  glm::mat4       camera(1.0f);
  camera[1]  = glm::vec4(glm::vec3(view.up), 0.0f);
  camera[2]  = glm::vec4(-forward, 0.0f);
  camera[3]  = glm::vec4(to.eye, 1.0f);
  to.rollDeg = scene::viewThrough(camera, glm::distance(to.eye, to.target), to.lens).rollDeg;
  setView(to);
}

void Session::stopPlanet() {
  if(m_plants)
    m_plants->stop();
  if(m_planet)
    m_planet->stop();
}

void Session::planetWanted() {
  if(!m_planet)
    m_planet = std::make_unique<detail::Planet>(
        m_toUi, [this](const detail::PlanetMade& made) { planetMade(made); }, [this] { planetCutChanged(); });
  const bool was = m_planet->asked();
  m_planet->want(m_doc.stage.backdrop, planetClearing(), m_planetsFolder);
  m_planet->readFileAgain(m_doc.stage.backdrop, m_planetsFolder);
  if(m_planet->asked())
    m_planet->eyeAt(glm::dvec3(m_camera.view().eye) - glm::dvec3(0.0, double(m_planet->floor()), 0.0));
  if(!m_planet->asked()) {
    m_planetError.clear();
    m_planetMadeMs = 0.0;
  }
  if(was != m_planet->asked() && m_planetListener)
    m_planetListener();
  drawScene();  // with the planet's cut, or without one gone
}

void Session::planetMade(const detail::PlanetMade& made) {
  m_planetMadeMs = made.ms;
  m_planetError  = made.error;
  if(!made.error.empty())
    m_errors.push_back(made.error + ": the planet's seed stands in");
  // a planet file's site that is not dry land gives way to the seed's own: said, or its author never
  // learns the figures stand elsewhere (the old renderer's)
  if(const auto& features = made.world->spec.features;
     features && features->site && glm::length(*features->site - made.world->frame.site) > 1e-9)
    m_notices.push_back({.about = Notice::About::World,
                         .text = "The planet file's site is not on dry land: the figures stand where the planet's seed puts them"});
  // a planet an author made: its seed, radius, sea and hills are the file's, which the World tab shows
  // and a save writes (the old renderer's readPlanetFile)
  if(made.file) {
    const scene::Backdrop own = world::withFile(m_doc.stage.backdrop, *made.file);
    if(!(own == m_doc.stage.backdrop)) {
      m_doc.stage.backdrop = own;
      m_display.setStage(m_doc.stage);
      stageEdited();
      if(m_stageListener)
        m_stageListener();
    }
  }
  if(m_planetListener)
    m_planetListener();
}

void Session::planetCutChanged() {
  plantsWanted();  // the plants of the cut drawn
  drawScene();
  if(m_planetListener)
    m_planetListener();
}

double Session::planetClearing() const {
  // as far as what stands in the scene reaches from where the figures stand, as last measured
  return world::levelFor(m_planet ? m_planet->reach() : std::nullopt);
}

void Session::addPlanet(const std::shared_ptr<scene::RenderScene>& scene,
                        const scene::Bounds&                       bounds,
                        const std::shared_ptr<const doc::Scene>&   version) {
  if(!m_planet)
    return;
  std::vector<uint32_t> props;
  props.reserve(m_propBounds.size());
  for(const auto& [id, drawn] : m_propBounds)
    props.push_back(id);
  m_planet->addTo(*scene, bounds.empty() ? 0.0f : bounds.min.y, props);
  // the planet level as far as what stands in the scene reaches, once it stands still
  if(m_planet->asked())
    m_planet->standing(scene, skinnedIn(version), m_propBounds, [this] {
      if(m_planet->asked())
        m_planet->want(m_doc.stage.backdrop, planetClearing(), m_planetsFolder);
    });
}

bool Session::planetStale() const {
  return m_planet && m_planet->stale();
}

void Session::planetFollows() {
  if(m_planet && m_planet->asked())
    m_planet->eyeAt(glm::dvec3(m_doc.stage.view.eye) - glm::dvec3(0.0, double(m_planet->floor()), 0.0));
}

}  // namespace fv::session
