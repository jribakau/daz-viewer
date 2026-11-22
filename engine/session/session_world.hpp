#pragma once

#include "engine/core/worker.hpp"
#include "engine/scene/backdrop.hpp"
#include "engine/scene/scene.hpp"
#include "engine/world/planet.hpp"
#include "engine/world/stream.hpp"

#include <glm/glm.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

/// The backdrop's planet as the session keeps it (session_world.cpp)
namespace fv::session::detail {

/// The quads of a planet the session draws: a whole cut, the sphere once over, shared by the draws that
/// send it
struct PlanetCut {
  std::vector<world::Chunk> chunks;
  uint64_t                  triangles = 0;
  uint64_t                  bytes     = 0;  ///< its meshes' vertices and triangles, as uploaded
};

/// What a planet's make brought, on the UI thread
struct PlanetMade {
  std::shared_ptr<const world::World>      world;
  std::shared_ptr<const world::PlanetFile> file;  ///< the planet file it was made from; none for a seed's own
  std::string error;                              ///< why the file asked for couldn't be read: the seed's own stands in
  double      ms = 0;
};

/// A planet under the scene: made from a backdrop on a worker of its own (its base map is a second or
/// more), cancelled when another is asked for, and only what changed made again (another clearing round
/// the figures makes the quads again on the same planet); then its ground streamed for the eye there, a
/// batch of quads at a time (world::Stream), each cut handed to the UI thread for the next draw. Its
/// map and Go to's list are made on a second worker, so they don't wait behind the ground.
class Planet {
public:
  using ToUi = std::function<void(std::function<void()>)>;

  /// `made` and `cut` are called on the UI thread (through `toUi`) once a planet is made and once the cut
  /// to draw has changed
  Planet(ToUi toUi, std::function<void(const PlanetMade&)> made, std::function<void()> cut);
  Planet(const Planet&)            = delete;
  Planet& operator=(const Planet&) = delete;
  ~Planet();
  /// Stops what its workers do and joins them
  void stop();

  /// Asks for what `backdrop` stands on round the scene, level `clearing` metres round the figures, its
  /// planet file in `planets`: made again only where it changed; none for a backdrop that isn't a planet
  void want(const scene::Backdrop& backdrop, double clearing, const std::filesystem::path& planets);
  /// The eye is at `eye` in the planet's frame (the figures' floor at its origin): its ground follows
  void eyeAt(const glm::dvec3& eye);

  /// Whether a planet is asked for
  bool asked() const { return m_key.has_value(); }
  /// The planet made, once it is
  const std::shared_ptr<const world::World>& world() const { return m_world; }
  /// Its planet file, once read; none for a seed's own
  const std::shared_ptr<const world::PlanetFile>& file() const { return m_file; }
  /// The cut to draw; none before the first is whole
  const std::shared_ptr<const PlanetCut>& cut() const { return m_cut; }
  /// Whether the cut changed since it was last added to a scene (addTo), or a planet went
  bool stale() const { return m_cutVersion != m_drawnVersion; }
  /// The floor the cut was last placed on, scene units
  float floor() const { return m_floor; }

  /// Adds the cut to `scene`, placed on a floor at `floor` (the scene's lowest point): its quads' ground
  /// and water, their two materials, and what the renderer draws of the rest (RenderScene::world)
  void addTo(scene::RenderScene& scene, float floor);

  /// Draws the planet's map of `view` on the second worker; `done` gets it on the UI thread, unless another
  /// is asked for first
  void drawMap(const world::ChartView& view, std::function<void(world::PlanetMap)> done);
  /// Lists Go to's places on the second worker; `done` gets them on the UI thread
  void listSpots(std::function<void(std::vector<world::Spot>)> done);

  /// The materials a planet's ground and water are drawn with (addTo): its vertices' colours on a rough
  /// surface; clear water, which the path tracer meets as the water's surface (shaders/world_sea.h)
  static scene::Material groundMaterial();
  static scene::Material waterMaterial();

private:
  /// What a planet is made again for: what makes its land (a file's or a seed's)
  struct Key {
    std::string planet;
    int         seed                         = 0;
    double      radiusKm                     = 0.0;
    double      sea                          = 0.0;
    double      relief                       = 0.0;
    bool        operator==(const Key&) const = default;
  };
  /// The eye as the UI thread last gave it, which the streaming job reads between batches
  struct Eye {
    std::mutex mutex;
    glm::dvec3 at{0.0, 1.7, 0.0};
    uint64_t   version   = 0;
    bool       following = false;  ///< a streaming job is under way, and will see a newer eye
  };

  /// Drops the planet: none asked for, and its cut not drawn
  void drop();
  /// Starts streaming `world`'s ground anew on the worker (the same planet levelled otherwise), as another
  /// generation: the streaming under way stops
  void restream(std::shared_ptr<const world::World> world);
  /// The streaming job: follows the eye and makes what it wants a batch at a time, handing each changed cut
  /// to the UI thread, until nothing is wanted and the eye hasn't moved (the worker's)
  void follow(uint64_t generation);
  /// Hands the stream's cut to the UI thread (the worker's)
  void handCut(uint64_t generation);
  /// Has the worker follow the eye, unless it is (UI thread)
  void startFollowing();

  ToUi                                   m_toUi;
  std::function<void(const PlanetMade&)> m_made;
  std::function<void()>                  m_cutChanged;

  // the UI thread's
  std::optional<Key>                       m_key;
  double                                   m_clearing = 0.0;
  std::shared_ptr<const world::World>      m_world;
  std::shared_ptr<const world::PlanetFile> m_file;
  std::shared_ptr<const PlanetCut>         m_cut;
  uint64_t                                 m_cutVersion   = 0;
  uint64_t                                 m_drawnVersion = 0;
  float                                    m_floor        = 0.0f;
  std::shared_ptr<std::atomic<bool>>       m_stop;     // the make under way's
  std::shared_ptr<std::atomic<bool>>       m_mapStop;  // the map being drawn's
  uint64_t                                 m_mapsAsked = 0;

  // shared with the workers
  std::atomic<uint64_t> m_generation{0};  // of the planet asked for: a job of another is nobody's
  std::shared_ptr<Eye>  m_eye = std::make_shared<Eye>();
  // the worker's alone
  std::shared_ptr<world::Stream> m_stream;
  uint64_t                       m_streamGeneration = 0;

  // last: their jobs read the rest
  core::Worker m_maker;  // makes the planet and streams its ground
  core::Worker m_asker;  // draws its map and lists Go to's places
};

}  // namespace fv::session::detail
