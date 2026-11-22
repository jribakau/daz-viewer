#pragma once

#include "engine/scene/backdrop.hpp"
#include "engine/scene/scene.hpp"
#include "engine/world/chart.hpp"
#include "engine/world/features.hpp"
#include "engine/world/world.hpp"

#include <glm/glm.hpp>

#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

/// A backdrop's planet as the World tab asks for it: the planet files an author made (their folder's
/// <id>.json, features.hpp's PlanetFile), the world::Spec a backdrop and its file ask for, how far round
/// the figures it is level, and the places its Go to goes to (the old renderer's fv_host_world.cpp
/// planet.places and planet.goto)
namespace fv::world {

/// A planet file in the planets' folder: its id (its name without .json) and the name it gives itself
struct PlanetName {
  std::string id;
  std::string name;
  bool        operator==(const PlanetName&) const = default;
};

/// The planet files in `folder`, by the names they give themselves (case aside); a file whose id isn't a
/// planet's name (scene::isPlanetName) or that can't be read left out. None without the folder.
std::vector<PlanetName> planetNames(const std::filesystem::path& folder);

/// The planet file `id` in `folder` (features.hpp's parsePlanet)
/// @return it, or what is wrong with it for the user
std::expected<PlanetFile, std::string> readPlanetFile(const std::filesystem::path& folder, const std::string& id);

/// `backdrop` with what `file` gives of a planet's seed, radius, sea and hills in place of its own (the old
/// renderer's readPlanetFile: the World tab then shows them, and a save writes them)
scene::Backdrop withFile(scene::Backdrop backdrop, const PlanetFile& file);

/// The planet `backdrop` asks for, level within `clearing` metres of where the figures stand, with what
/// `placed` puts on it by hand (none: the seed's own land)
Spec planetSpec(const scene::Backdrop& backdrop, std::shared_ptr<const Features> placed, double clearing);

/// How far round where the figures stand the ground is to be level for what stands in the scene, its
/// furthest reach from there `reach` metres (none: kClearing): a few metres past it in steps of
/// kClearingStep, so a prop dragged about makes the ground again only now and then (the old renderer's
/// levelFor)
inline constexpr double kClearingStep   = 10.0;
inline constexpr double kClearingMargin = 4.0;
double                  levelFor(std::optional<double> reach);

/// What stands over the floor no higher than this, metres, keeps the land level under it (the old
/// renderer's kOverhead): a prop higher up (a bird, a balloon) is no reason to level the land
inline constexpr double kOverhead = 25.0;
/// Whether a placement of a scene is posed by a skin (a figure, what it wears): by what placed it, its prop
/// (scene::Placement::prop) and the part of its model (Placement::modelPart)
using SkinnedPart = std::function<bool(uint32_t prop, uint32_t modelPart)>;
/// How far what stands in `scene` reaches from where the figures stand, on the plan, metres: the furthest
/// point of a triangle that is anywhere between the floor (`floor`, the scene's height) and kOverhead over it,
/// of the parts placed by a prop (not the planet's own) that no skin poses (`skinned`). The old renderer's
/// Standing, read from the triangles as fed: a skinned mesh it left out. None where nothing stands.
std::optional<double> standingReach(const scene::RenderScene& scene, double floor, const SkinnedPart& skinned);

/// A place Go to goes to: where the figures stand (kind "home"), what the planet file names (a "place",
/// a "region", a feature by its kind), or the nearest ground of a biome ("ground"), with how far it is
/// from the figures round the planet, metres
struct Spot {
  std::string name;
  std::string kind;
  glm::dvec2  at{0.0};  ///< latitude and longitude, degrees, as a planet file writes them
  double      distance                      = 0.0;
  bool        operator==(const Spot&) const = default;
};
/// The nearest biome's ground is looked for on a sweep of points this share of the radius apart: about
/// 30 thousand whatever the radius
inline constexpr double kSpotsSweep = 1.0 / 50.0;
/// A biome's ground nearer the figures than this is theirs, metres: not listed as somewhere to go
inline constexpr double kSpotsNear = 1500.0;

/// What Go to lists on `world` (the old renderer's planet.places): where the figures stand; what its
/// file names (`settlement`'s named places and regions, its features), nearest first, a name once; then
/// the nearest wood, grassland, steppe, desert, tundra, snowfield and beach it has. A sweep of the planet:
/// tens of milliseconds, off the UI thread.
std::vector<Spot> goToSpots(const World& world, const Settlement* settlement);

/// How a spot is told in the list: its name with a capital, and how far it is unless it is where the
/// figures stand (the old app's planetSpotLabel)
std::string spotLabel(const Spot& spot);

/// A view of the scene: where the eye is, what it looks at, and which way is up
struct View {
  glm::dvec3 eye{0.0};
  glm::dvec3 target{0.0};
  glm::dvec3 up{0.0, 1.0, 0.0};
};
/// How high over a place Go to puts the view, and how far ahead it looks down to, metres
inline constexpr double kGoToOver  = 30.0;
inline constexpr double kGoToAhead = 150.0;
/// The figures from a few metres off, the view Go to's "home" goes to: from where, at what
inline constexpr glm::dvec3 kHomeEye{0.0, 4.0, 12.0};
inline constexpr glm::dvec3 kHomeTarget{0.0, 1.2, 0.0};
/// The view Go to moves to for `spot` (the old renderer's planet.goto), in the planet's scene frame (the
/// figures' floor at its origin): the figures from a few metres off, or over the place a little, looking
/// north and down to the ground ahead, its up the planet's there (viewUp)
View goToView(const World& world, const Spot& spot);

/// What the map draws over the planet's image (the old renderer's planet.map): the features its file
/// puts on the land, the regions it says people lived in more or less, and the places it names, each by
/// latitude and longitude, degrees, as a planet file writes them
struct MapMarks {
  struct Feature {
    std::string kind;  ///< land, sea, range, peak, basin, plain
    std::string name;
    glm::dvec2  from{0.0}, to{0.0};  ///< its line: a point where the two are the same
    double      widthKm = 0.0;       ///< how far it reaches from its line
  };
  struct Region {
    std::string name;
    glm::dvec2  from{0.0}, to{0.0};
    double      widthKm = 0.0;
    double      amount  = 1.0;  ///< its places against elsewhere's: 0 none, 2 twice as many
  };
  struct Place {
    glm::dvec2  at{0.0};
    std::string kind;  ///< of the places' catalogue (a hamlet, a farm)
    std::string name;
  };
  std::vector<Feature> features;
  std::vector<Region>  regions;
  std::vector<Place>   places;
};
/// What `world` and its file (none: a seed's own) put on the map
MapMarks mapMarks(const World& world, const PlanetFile* file);

/// A map of a planet as the World tab's Map shows it: the image of a window (chart.hpp's chartImage, RGB
/// rows from the north), and what is drawn over it
struct PlanetMap {
  ChartView            view;
  std::vector<uint8_t> rgb;             ///< view.width x view.height pixels; empty when none was drawn
  double               metres   = 0.0;  ///< a pixel north to south
  double               radiusKm = 0.0;
  glm::dvec2           site{0.0};  ///< where the figures stand, latitude and longitude
  MapMarks             marks;
  std::string          error;  ///< why there is none: no planet stands
};

/// A latitude and longitude as a planet file writes them, "[lat, lon]", as fine as a pixel of
/// `degreesAPixel` needs (the old app's formatLatLon): one to four places, the longitude taken round
std::string formatLatLon(glm::dvec2 at, double degreesAPixel);

}  // namespace fv::world
