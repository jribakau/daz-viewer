#pragma once

#include "engine/core/later.hpp"
#include "engine/core/worker.hpp"
#include "engine/scene/backdrop.hpp"
#include "engine/scene/scene.hpp"
#include "engine/world/planet.hpp"
#include "engine/world/stream.hpp"

#include <glm/glm.hpp>

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

/// The backdrop's planet as the session keeps it (session_world.cpp)
namespace fv::session::detail {

/// The quads of a planet the session draws: a whole cut, the sphere once over, shared by the draws that
/// send it, with the planet it was cut from
struct PlanetCut {
  std::vector<world::Chunk>           chunks;
  std::shared_ptr<const world::World> world;          ///< what it is of: where its sea stands, its water
  uint64_t                            planet    = 0;  ///< which planet asked for (Planet::asking()) it is of
  uint64_t                            triangles = 0;
  uint64_t                            bytes     = 0;  ///< its meshes' vertices and triangles, as uploaded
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
/// map, Go to's list and how far the scene's props reach are worked out on a second worker, so they don't
/// wait behind the ground.
class Planet {
public:
  using ToUi = std::function<void(std::function<void()>)>;
  /// What the scene drawn has stood still this long, its props where they were, is measured for how far it
  /// reaches round the figures (the old renderer's two checks 400 ms apart): a prop dragged, or played,
  /// levels the land once it stops
  static constexpr auto kStandStill = std::chrono::milliseconds(800);
  /// An eye that stopped with a speed still is followed again where it stands this often, its speed
  /// dying down a step at a time (world::Stream::follow): a few of the old renderer's frames
  static constexpr auto kSpeedStep = std::chrono::milliseconds(100);

  /// `made` and `cut` are called on the UI thread (through `toUi`) once a planet is made and once the cut
  /// to draw has changed
  Planet(ToUi toUi, std::function<void(const PlanetMade&)> made, std::function<void()> cut);
  Planet(const Planet&)            = delete;
  Planet& operator=(const Planet&) = delete;
  ~Planet();
  /// Stops what its workers do and joins them
  void stop();

  /// Asks for what `backdrop` stands on round the scene, level `clearing` metres round the figures, its
  /// planet file in `planets`: made again only where it changed (the same planet asked to be level
  /// another distance while it is made is made so); none for a backdrop that isn't a planet
  void want(const scene::Backdrop& backdrop, double clearing, const std::filesystem::path& planets);
  /// The backdrop was set: a planet file's planet that stands has its file read again (on the second
  /// worker), and is made again when the file says otherwise now. The old renderer read it at every
  /// backdrop.set: a file edited since is the planet from the next change on.
  void readFileAgain(const scene::Backdrop& backdrop, const std::filesystem::path& planets);
  /// The eye is at `eye` in the planet's frame (the figures' floor at its origin): its ground follows
  void eyeAt(const glm::dvec3& eye);
  /// Its quads are made by `plan` beyond their ground (what stands on them, a far wood's canopy: the
  /// plants'; none: bare), on a planet whose plants are drawn (`planted`: World::planted) and whose far woods
  /// are a canopy (`canopied`); the planet standing streamed again so. Kept for every planet made after.
  void plant(std::shared_ptr<const world::ChunkPlan> plan, bool planted, bool canopied);

  /// Whether a planet is asked for
  bool asked() const { return m_key.has_value(); }
  /// Which planet is asked for: another number is another planet (its places, its map), the same one
  /// levelled otherwise the same
  uint64_t asking() const { return m_asking; }
  /// The planet asked for, once made
  const std::shared_ptr<const world::World>& world() const { return m_world; }
  /// Its planet file, once read; none for a seed's own
  const std::shared_ptr<const world::PlanetFile>& file() const { return m_file; }
  /// The cut to draw (the last planet's until the one asked for has one whole); none before the first
  const std::shared_ptr<const PlanetCut>& cut() const { return m_cut; }
  /// Whether the planet asked for stands: made, and a cut of it drawn whole
  bool ready() const { return m_world && m_cut && m_cut->planet == m_asking; }
  /// Whether the cut changed since it was last added to a scene (addTo), or a planet went
  bool stale() const { return m_cutVersion != m_drawnVersion; }
  /// The floor the cut is placed on, scene units
  float floor() const { return m_floor; }

  /// Adds the cut to `scene` on the floor: its quads' ground and water, their two materials, and what the
  /// renderer draws of the rest, of the planet it was cut from (RenderScene::world). The floor is the
  /// scene's lowest point `lowest`, taken again only when other props draw than when it was last taken
  /// (`props`: their ids; one added, gone, read or hidden), not as they pose, play or are dragged: the old
  /// renderer's autoGround, which a structural change alone measured
  void addTo(scene::RenderScene& scene, float lowest, const std::vector<uint32_t>& props);

  /// How far what stands in the scene reaches round the figures, as last measured (standing()); none
  /// before, or where nothing stands
  const std::optional<double>& reach() const { return m_reach; }
  /// The scene drawn: `scene` as flattened, what its placements are of (`skinned`), each prop's bounds
  /// (`bounds`). Once its props have stood still kStandStill, where they are measured on the second worker
  /// (world::standingReach, over the floor), and `stood` is called on the UI thread if it reaches
  /// otherwise than it did. A draw that moved no prop (another cut of the ground) changes nothing.
  void standing(std::shared_ptr<const scene::RenderScene> scene,
                world::SkinnedPart                        skinned,
                const std::map<uint32_t, scene::Bounds>&  bounds,
                std::function<void()>                     stood);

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
  /// The eye as the UI thread last gave it, which the streaming job reads between batches, and waits on
  /// while the eye stands with a speed still
  struct Eye {
    std::mutex              mutex;
    std::condition_variable wake;  ///< the eye moved, or the streaming job is nobody's now
    glm::dvec3              at{0.0, 1.7, 0.0};
    uint64_t                version   = 0;
    bool                    following = false;  ///< a streaming job is under way, and will see a newer eye
  };

  /// Makes another planet of `backdrop` (as the clearing asked, m_clearing): the one being made is
  /// nobody's, and the cut drawn stays until the new one's is whole
  void make(const scene::Backdrop& backdrop, const std::filesystem::path& planets);
  /// Drops the planet: none asked for, its cut not drawn, and what the worker holds of it let go
  void drop();
  /// Starts streaming `world`'s ground anew on the worker (the same planet levelled or planted otherwise), as
  /// another generation: the streaming under way stops
  void restream(std::shared_ptr<const world::World> world);
  /// `w` planted as asked (plant()): itself where it is so
  world::World plantedAs(world::World w) const;
  /// How the quads are made and the planet planted, as last asked (plant()): any thread
  struct Planting {
    std::shared_ptr<const world::ChunkPlan> plan;
    bool                                    planted  = false;
    bool                                    canopied = false;
  };
  Planting plantingAsked() const;
  /// The streaming job: follows the eye and makes what it wants a batch at a time, handing each changed cut
  /// to the UI thread, until nothing is wanted and the eye stands with no speed (the worker's)
  void follow(uint64_t generation);
  /// Hands the stream's cut to the UI thread (the worker's)
  void handCut(uint64_t generation);
  /// Has the worker follow the eye, unless it is (UI thread)
  void startFollowing();
  /// Wakes a streaming job waiting on the eye: another generation, or the eye moved
  void wake();

  ToUi                                   m_toUi;
  std::function<void(const PlanetMade&)> m_made;
  std::function<void()>                  m_cutChanged;

  // the UI thread's
  std::optional<Key>                               m_key;
  uint64_t                                         m_asking   = 0;
  double                                           m_clearing = 0.0;  // asked for
  std::shared_ptr<const world::World>              m_world;
  std::shared_ptr<const world::PlanetFile>         m_file;
  std::shared_ptr<const PlanetCut>                 m_cut;
  uint64_t                                         m_cutVersion   = 0;
  uint64_t                                         m_drawnVersion = 0;
  float                                            m_floor        = 0.0f;
  std::optional<std::vector<uint32_t>>             m_floorFor;  // the props drawn when the floor was taken
  std::shared_ptr<std::atomic<bool>>               m_stop;      // the make under way's
  std::shared_ptr<std::atomic<bool>>               m_mapStop;   // the map being drawn's
  uint64_t                                         m_mapsAsked = 0;
  std::optional<double>                            m_reach;
  std::optional<std::map<uint32_t, scene::Bounds>> m_standingFor;  // the props' bounds last measured, or to be
  uint64_t                                         m_standingAsked = 0;
  std::shared_ptr<const world::ChunkPlan>          m_plan;  // how its quads are made, the plants'
  bool                                             m_planted  = false;
  bool                                             m_canopied = false;

  // shared with the workers
  mutable std::mutex    m_plantingMutex;
  Planting              m_planting;            // plant()'s, which a make reads once its planet is baked
  std::atomic<uint64_t> m_generation{0};       // of the planet asked for: a job of another is nobody's
  std::atomic<double>   m_clearingAsked{0.0};  // what a make levels its planet to once baked
  std::shared_ptr<Eye>  m_eye = std::make_shared<Eye>();
  // the worker's alone
  std::shared_ptr<world::Stream>          m_stream;
  std::shared_ptr<const world::ChunkPlan> m_streamPlan;  // what the stream's quads are made by
  uint64_t                                m_streamGeneration = 0;
  uint64_t                                m_streamPlanet     = 0;

  // last: their jobs read the rest
  core::Later  m_stillness;  // measures what stands once it has stood still
  core::Worker m_maker;      // makes the planet and streams its ground
  core::Worker m_asker;      // draws its map, lists Go to's places, measures what stands
};

}  // namespace fv::session::detail
