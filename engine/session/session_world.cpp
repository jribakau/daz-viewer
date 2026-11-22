// The backdrop's planet (session_world.hpp): the session's World tab, its planet made on a worker of its
// own, its ground streamed for the eye and drawn with the document's scene, its map and its Go to.

#include "engine/session/session.hpp"
#include "engine/session/session_world.hpp"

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

/// What stands over the floor this high, metres, keeps the planet level under it (the old renderer's
/// kOverhead): a prop higher up (a bird, a balloon) is no reason to level the land
constexpr double kOverhead = 25.0;
/// A planet's lakes and rivers: clear, as smooth as still water, of water's index
constexpr float kWaterRoughness = 0.02f;
constexpr float kWaterIor       = 1.33f;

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
  m_asker.stop();
  m_maker.stop();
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
  ++m_generation;
  if(m_stop)
    m_stop->store(true);
  m_stop.reset();
  m_world.reset();
  m_file.reset();
  if(m_cut) {
    m_cut.reset();
    ++m_cutVersion;  // drawn again without it
  }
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
  if(m_key == key && (clearing == m_clearing || m_world)) {
    // the same planet, level another distance round the figures: its quads made again, nothing else
    if(clearing != m_clearing) {
      m_clearing = clearing;
      m_world    = std::make_shared<const world::World>(world::withClearing(*m_world, clearing));
      restream(m_world);
    }
    return;
  }
  // another planet: the one being made is nobody's, and the cut drawn stays until the new one's is whole
  m_key      = key;
  m_clearing = clearing;
  m_world.reset();
  m_file.reset();
  if(m_stop)
    m_stop->store(true);
  m_stop                    = std::make_shared<std::atomic<bool>>(false);
  const uint64_t generation = ++m_generation;
  m_maker.post([this, backdrop, clearing, planets, generation, stop = m_stop] {
    if(m_generation.load() != generation)
      return;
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
    auto w = std::make_shared<const world::World>(
        world::make(world::planetSpec(asked, std::move(placed), clearing), {.stop = stop.get()}));
    if(stop->load() || m_generation.load() != generation)
      return;  // of a planet nobody waits for now
    made.ms    = msSince(started);
    made.world = w;
    LOGI("Planet: made in %.0f ms (%.0f km in radius, %u map cells a face, %u lakes, %zu river pieces)\n", made.ms,
         w->spec.radius / 1000.0, w->base ? w->base->grid.cells() : 0u, w->base ? w->base->lakes : 0u,
         w->base ? w->base->pieces.size() : size_t(0));
    m_toUi([this, made, generation] {
      if(m_generation.load() != generation)
        return;
      m_world = made.world;
      m_file  = made.file;
      if(m_made)
        m_made(made);
    });
    m_stream           = std::make_shared<world::Stream>(w);
    m_streamGeneration = generation;
    follow(generation);
  });
}

void Planet::restream(std::shared_ptr<const world::World> w) {
  // the streaming under way is of the planet levelled otherwise: it stops, and its cuts are nobody's (the one
  // drawn stays until the new one is whole)
  const uint64_t generation = ++m_generation;
  m_maker.post([this, w = std::move(w), generation] {
    if(m_generation.load() != generation)
      return;
    m_stream           = std::make_shared<world::Stream>(w);
    m_streamGeneration = generation;
    follow(generation);
  });
}

void Planet::eyeAt(const glm::dvec3& eye) {
  {
    std::scoped_lock lock(m_eye->mutex);
    if(m_eye->at == eye)
      return;
    m_eye->at = eye;
    ++m_eye->version;
  }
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
  world::Stream& stream  = *m_stream;
  const auto     started = Clock::now();
  bool           told    = !stream.shown().empty();  // the first cut's time, said once
  uint64_t       seen    = ~uint64_t(0);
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
    if(version != seen) {
      stream.follow(eye, secondsNow());
      seen = version;
    }
    std::vector<world::Quad> ask = stream.wanted();
    if(ask.empty()) {
      // nothing wanted: done, unless the eye moved meanwhile
      std::scoped_lock lock(m_eye->mutex);
      if(m_eye->version == seen) {
        m_eye->following = false;
        return;
      }
      continue;
    }
    std::vector<world::Chunk> chunks(ask.size());
    world::parallelFor(ask.size(), 1, [&](size_t begin, size_t end) {
      for(size_t i = begin; i < end && m_generation.load() == generation; i++)
        chunks[i] = world::makeChunk(stream.world(), ask[i]);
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
  auto cut = std::make_shared<PlanetCut>();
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

void Planet::addTo(scene::RenderScene& scene, float floor) {
  m_drawnVersion = m_cutVersion;
  m_floor        = floor;
  if(!m_cut || m_cut->chunks.empty() || !m_world)
    return;
  const world::World& w      = *m_world;
  const glm::dvec3    lift   = glm::dvec3(0.0, double(floor), 0.0);
  const auto          ground = uint32_t(scene.materials.size());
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
  draw->floor          = double(floor);
  draw->radius         = w.spec.radius;
  draw->groundMaterial = ground;
  draw->waterMaterial  = water;
  draw->albedo         = w.albedo;
  draw->waterAt        = [world = m_world, lift](const glm::dvec3& point) {
    const double level = world::inlandWaterOver(*world, point - lift);
    return level > world::kDry ? level : scene::WorldDraw::kNoWater;
  };
  scene.world = std::move(draw);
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
}

void Session::setPlanetsFolder(std::filesystem::path folder) {
  m_planetsFolder = std::move(folder);
  planetWanted();
}

Session::PlanetInfo Session::planet() const {
  PlanetInfo info;
  if(!m_planet || !m_planet->asked())
    return info;
  info.stand  = m_planet->cut() && m_planet->world() ? PlanetInfo::Stand::Ready : PlanetInfo::Stand::Making;
  info.makeMs = m_planetMadeMs;
  info.error  = m_planetError;
  if(const auto& w = m_planet->world()) {
    info.radiusKm = w->spec.radius / 1000.0;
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
  // leaning so its horizon is the planet's there, level: the roll that takes the upright view's up to the
  // planet's, about the line of sight
  const glm::dvec3 forward = glm::normalize(view.target - view.eye);
  const glm::dvec3 upright = glm::normalize(glm::dvec3(0.0, 1.0, 0.0) - forward * forward.y);
  glm::dvec3       wanted  = view.up - forward * glm::dot(view.up, forward);
  to.rollDeg               = 0.0f;
  if(glm::length(wanted) > 1e-9 && std::abs(forward.y) < 1.0 - 1e-9) {
    wanted                 = glm::normalize(wanted);
    const glm::dvec3 right = glm::cross(forward, upright);
    to.rollDeg = float(std::atan2(glm::dot(wanted, right), glm::dot(wanted, upright)) * 180.0 / 3.14159265358979323846);
  }
  setView(to);
}

void Session::stopPlanet() {
  if(m_planet)
    m_planet->stop();
}

void Session::planetWanted() {
  if(!m_planet)
    m_planet = std::make_unique<detail::Planet>(
        m_toUi, [this](const detail::PlanetMade& made) { planetMade(made); }, [this] { planetCutChanged(); });
  const bool was = m_planet->asked();
  m_planet->want(m_doc.stage.backdrop, planetClearing(), m_planetsFolder);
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
  drawScene();
  if(m_planetListener)
    m_planetListener();
}

double Session::planetClearing() const {
  // as far as what stands in the scene over the floor reaches from where the figures stand, its bounds'
  // corners on the plan of the floor
  const float           floor = m_planet ? m_planet->floor() : 0.0f;
  std::optional<double> reach;
  for(const auto& [prop, bounds] : m_propBounds) {
    if(bounds.empty() || double(bounds.min.y) > double(floor) + kOverhead)
      continue;
    const double x = std::max(std::abs(double(bounds.min.x)), std::abs(double(bounds.max.x)));
    const double z = std::max(std::abs(double(bounds.min.z)), std::abs(double(bounds.max.z)));
    reach          = std::max(reach.value_or(0.0), std::hypot(x, z));
  }
  return world::levelFor(reach);
}

void Session::addPlanet(scene::RenderScene& scene, const scene::Bounds& bounds) {
  if(m_planet)
    m_planet->addTo(scene, bounds.empty() ? 0.0f : bounds.min.y);
}

bool Session::planetStale() const {
  return m_planet && m_planet->stale();
}

void Session::planetFollows() {
  if(m_planet && m_planet->asked())
    m_planet->eyeAt(glm::dvec3(m_doc.stage.view.eye) - glm::dvec3(0.0, double(m_planet->floor()), 0.0));
}

void Session::planetScened() {
  // the scene's props stood where they reach now: the planet is level that far round the figures
  if(m_planet && m_planet->asked())
    m_planet->want(m_doc.stage.backdrop, planetClearing(), m_planetsFolder);
}

}  // namespace fv::session
