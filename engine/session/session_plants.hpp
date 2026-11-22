#pragma once

#include "engine/core/later.hpp"
#include "engine/core/worker.hpp"
#include "engine/plants/garden.hpp"
#include "engine/plants/kit.hpp"
#include "engine/plants/land.hpp"
#include "engine/plants/planet_plants.hpp"
#include "engine/scene/backdrop.hpp"
#include "engine/scene/scene.hpp"
#include "engine/session/plants_info.hpp"
#include "engine/session/session_world.hpp"
#include "engine/world/stream.hpp"

#include <glm/glm.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

/// The backdrop's plants as the session keeps them (session_plants.cpp)
namespace fv::session::detail {

/// What the plants draw, made on their worker and handed to the UI thread for the next draw: the garden's
/// parts placed (a variant's at each of its places, a tile's where it lies), in the backdrop's frame (the
/// figures' floor at y = 0), and a meadow's or a forest's own ground
struct PlantsCut {
  /// Land's own ground (a meadow's, a forest's): its mesh, its material and the images that reads
  struct Ground {
    std::shared_ptr<const scene::Vertices>           vertices;
    scene::SharedVector<uint32_t>                    indices;
    scene::Material                                  material;
    std::vector<std::shared_ptr<const scene::Image>> images;
    glm::vec3                                        albedo{0.1F};  ///< what the land reflects from afar
  };
  std::shared_ptr<const plants::Garden> garden;
  std::shared_ptr<const Ground>         ground;      ///< none on a planet
  std::vector<scene::Placement>         placements;  ///< of the garden's parts
  uint64_t                              plants = 0;  ///< what they draw: each plant of a tile too
  uint64_t                              planet = 0;  ///< the planet (Planet::asking()) they stand on; 0 the land
  bool                                  land   = false;
};

/// What a planet's quad holds of the plants (its world::ChunkExtra): what stands on it, about its ground's
/// centre, the furthest seen first, and how far from its middle they reach
struct PlanetPlants final : world::ChunkExtra {
  std::vector<plants::Stand> stands;
  double                     round = 0.0;
};

/// The backdrop's plants (the old renderer's fv_host_backdrop.cpp and the plants of fv_host_world.cpp): the
/// kit read on a worker of its own (a tree's file is hundreds of megabytes) and kept by file, only what
/// the backdrop plants; then planted on a second worker for the land and the eye: a meadow's or a forest's
/// layers once (again when what stands in the scene is another), its grass and drifts as tiles round the
/// figures and the eye, laid again as the eye moves; a planet's plants with its quads (Planet::plant's plan:
/// what stands on each, a far wood's canopy), each shown from as near as it is seen, and its grass round
/// the figures and the eye. Each cut is handed to the UI thread for the next draw.
class Plants {
public:
  using ToUi = std::function<void(std::function<void()>)>;
  /// The land's or a planet's tiles are laid again once the eye has gone this far, metres (a tile is two
  /// across at the least, and stays a little past where it would be laid)
  static constexpr double kLandRetile   = 1.0;
  static constexpr double kPlanetRetile = 3.0;
  /// A quad's plants are shown by their distance again once the eye has gone this share of its distance to
  /// the quad (of kPlantsNear, nearer): a step of a plant's growing in is a third to an eighth of
  /// kGrowsOver of its reach (the old renderer's kPlantsAgain)
  static constexpr double kPlantsAgain = 0.02;
  static constexpr double kPlantsNear  = 40.0;
  /// What stands in the scene is measured once it has stood still this long (the old renderer's two checks
  /// 400 ms apart)
  static constexpr auto kStandStill = std::chrono::milliseconds(800);

  using Info = PlantsInfo;

  /// `cut` is called on the UI thread once the cut to draw has changed, `state` once the info has
  Plants(ToUi toUi, std::function<void()> cut, std::function<void()> state);
  Plants(const Plants&)            = delete;
  Plants& operator=(const Plants&) = delete;
  ~Plants();
  /// Stops what its workers do and joins them
  void stop();

  /// The kit's folder (the app's assets/backdrop): read again, as it is now, the next time it is wanted
  void                         setKitFolder(const std::filesystem::path& folder);
  const std::filesystem::path& kitFolder() const { return m_kitFolder; }
  /// The kit as it is on disk now, read again (after a fetch)
  void kitChanged();
  /// What the backdrop plants: read and planted as asked (a planet's plants once its quads are made with
  /// them: planetPlan)
  void want(const scene::Backdrop& backdrop);
  /// The eye, and where the figures stand (the scene's middle on its floor), in the backdrop's frame: the
  /// tiles and a planet's plants follow
  void eyeAt(const glm::dvec3& eye, const glm::dvec3& figures);
  /// The planet's cut drawn (its quads with what stands on them), and which planet it is of
  void planetCut(std::shared_ptr<const PlanetCut> cut, uint64_t planet);
  /// What stands in the scene drawn: once it has stood still kStandStill, the props' triangles near the
  /// floor (`floor`) are measured on the worker (plants::Standing), and the land kept clear of them
  void standing(std::shared_ptr<const scene::RenderScene>              scene,
                std::function<bool(uint32_t prop, uint32_t modelPart)> skinned,
                const std::map<uint32_t, scene::Bounds>&               bounds,
                float                                                  floor);

  /// How a planet's quads are made with the plants (what stands on each, its far woods' canopy), and
  /// whether it is planted so: none while the kit isn't read, or for no planet
  struct PlanetPlan {
    std::shared_ptr<const world::ChunkPlan> plan;
    bool                                    planted  = false;
    bool                                    canopied = false;
  };
  const PlanetPlan& planetPlan() const { return m_planetPlan; }

  const Info& info() const { return m_info; }
  /// The cut to draw; none before the first
  const std::shared_ptr<const PlantsCut>& cut() const { return m_cut; }
  /// Whether the cut changed since it was last added to a scene
  bool stale() const { return m_cutVersion != m_drawnVersion; }
  /// How far round the figures the land's ground is level for what stands in the scene (levelFor)
  double landClearing() const { return m_clearing; }
  /// Adds the cut to `scene` on the floor `floor` (scene units): the garden's tables, its placements, a
  /// land's ground (and what the renderer is told of it: RenderScene::world, with no sea, where no planet
  /// stands). What is drawn is the plants of `planet` (0 for the land), else nothing.
  void addTo(scene::RenderScene& scene, float floor, uint64_t planet);

private:
  /// What the planting worker plants for: the UI's inputs as they were asked
  struct Ask {
    scene::Backdrop                           backdrop;
    std::shared_ptr<const plants::Garden>     base;  // the kit's models read
    std::shared_ptr<const plants::GroundMaps> ground;
    plants::KitGround                         kitGround;  // the land's ground as the kit lists it
    std::shared_ptr<const plants::Standing>   standing;
    double                                    clearing = 5.0;
    glm::dvec3                                eye{0.0, 1.7, 0.0};
    glm::dvec3                                figures{0.0};
    std::shared_ptr<const PlanetCut>          planetCut;
    uint64_t                                  planet = 0;
  };
  /// The planting worker's own: what it made last, kept while it is asked for the same
  struct Made;

  /// Reads the roles the backdrop plants that the garden hasn't (on the reader), the garden made of them
  void read();
  /// Asks the worker for a cut of the plants as the UI's inputs stand
  void plant();
  /// The worker's: a cut for `ask`, handed to the UI unless another was asked for since
  void planting(const Ask& ask, uint64_t asked);
  /// The planet plan for the garden and the backdrop now, given to whoever streams the planet
  void planPlanet();

  ToUi                  m_toUi;
  std::function<void()> m_cutChanged;
  std::function<void()> m_stateChanged;

  // the UI thread's
  std::filesystem::path                                                      m_kitFolder;
  std::shared_ptr<const plants::KitList>                                     m_kit;
  std::map<std::filesystem::path, std::shared_ptr<const plants::PlantModel>> m_models;   // read, by file
  std::shared_ptr<const plants::Garden>                                      m_base;     // of the roles read
  std::set<std::string>                                                      m_roles;    // the base garden's
  std::map<std::string, std::shared_ptr<const plants::GroundMaps>>           m_grounds;  // by kind, read
  bool                                                                       m_reading    = false;
  uint64_t                                                                   m_readsAsked = 0;
  uint64_t                                         m_statusAsked = 0;  // the kit's status read, of the folder now
  scene::Backdrop                                  m_backdrop;
  bool                                             m_wanted = false;  // a planted backdrop asked for
  glm::dvec3                                       m_eye{0.0, 1.7, 0.0};
  glm::dvec3                                       m_figures{0.0};
  glm::dvec3                                       m_askedEye{1.0e30};
  std::shared_ptr<const PlanetCut>                 m_planetCut;
  uint64_t                                         m_planet = 0;
  std::shared_ptr<const plants::Standing>          m_standingGrid;
  std::optional<std::map<uint32_t, scene::Bounds>> m_standingFor;
  uint64_t                                         m_standingAsked = 0;
  double                                           m_clearing      = plants::kClearing;
  PlanetPlan                                       m_planetPlan;
  std::shared_ptr<const plants::Garden>            m_planFor;  // the garden and density it is of
  double                                           m_planDensity = 0.0;
  std::shared_ptr<const PlantsCut>                 m_cut;
  uint64_t                                         m_cutVersion   = 0;
  uint64_t                                         m_drawnVersion = 0;
  Info                                             m_info;

  // shared with the workers
  std::atomic<uint64_t>              m_asked{0};  // the newest planting asked for: an older one is nobody's
  std::shared_ptr<std::atomic<bool>> m_readStop;
  // the planting worker's alone
  std::unique_ptr<Made> m_made;

  // last: their jobs read the rest
  core::Later  m_stillness;
  core::Worker m_reader;   // reads the kit's plants
  core::Worker m_planter;  // plants for the eye
};

}  // namespace fv::session::detail
