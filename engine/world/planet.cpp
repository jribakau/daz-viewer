#include "engine/world/planet.hpp"

#include "engine/world/chart.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>
#include <span>
#include <stdexcept>
#include <system_error>

namespace fv::world {

namespace {

constexpr char   kPlanetExtension[] = ".json";
constexpr double kMetresAKm         = 1000.0;
/// From these, a distance is told in whole kilometres, or in kilometres to a tenth
constexpr double kWholeKmFrom = 10000.0;
constexpr double kKmFrom      = 1000.0;
/// The finest and coarsest a latitude and longitude are written, in decimal places
constexpr int    kLeastPlaces = 1;
constexpr int    kMostPlaces  = 4;
constexpr double kTurnDeg     = 360.0;

std::string lower(std::string text) {
  std::ranges::transform(text, text.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return text;
}

/// A whole file's text; none when it can't be read
std::optional<std::string> textOf(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if(!in)
    return std::nullopt;
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

const char* featureName(FeatureKind k) {
  switch(k) {
    case FeatureKind::eLand:
      return "land";
    case FeatureKind::eSea:
      return "sea";
    case FeatureKind::eRange:
      return "range";
    case FeatureKind::ePeak:
      return "peak";
    case FeatureKind::eBasin:
      return "basin";
    case FeatureKind::ePlain:
      return "plain";
  }
  return "land";
}

/// What Go to calls the nearest ground of a biome (nearestGrounds)
std::string groundName(std::string_view biome) {
  if(biome == kBeachGround)
    return "the nearest beach";
  if(biome == "forest")
    return "the nearest wood";
  if(biome == "snow")
    return "the nearest snowfield";
  return "the nearest " + std::string(biome);
}

/// The middle of a feature's line, or its point
glm::dvec3 middleOf(const Feature& f) {
  const glm::dvec3 m = f.from + f.to;
  return glm::length(m) > 1e-9 ? glm::normalize(m) : f.from;
}

}  // namespace

std::vector<PlanetName> planetNames(const std::filesystem::path& folder) {
  std::vector<PlanetName> names;
  std::error_code         unreadable;
  if(folder.empty() || !std::filesystem::is_directory(folder, unreadable))
    return names;
  for(const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(folder, unreadable)) {
    const std::filesystem::path& path = entry.path();
    if(path.extension() != kPlanetExtension)
      continue;
    const std::u8string stem = path.stem().u8string();
    const std::string   id(stem.begin(), stem.end());
    if(!scene::isPlanetName(id))
      continue;
    const std::optional<std::string> text = textOf(path);
    if(!text)
      continue;
    // the name it gives itself, else its id; one that isn't a planet file is left out
    try {
      const PlanetFile file = parsePlanet(*text);
      names.push_back({.id = id, .name = file.name.empty() ? id : file.name});
    } catch(const std::exception&) {
    }
  }
  std::ranges::sort(names, [](const PlanetName& a, const PlanetName& b) { return lower(a.name) < lower(b.name); });
  return names;
}

std::expected<PlanetFile, std::string> readPlanetFile(const std::filesystem::path& folder, const std::string& id) {
  if(!scene::isPlanetName(id))
    return std::unexpected(std::format("{} isn't a planet's name: letters, digits, - and _", id));
  const std::optional<std::string> text = textOf(folder / (id + kPlanetExtension));
  if(!text)
    return std::unexpected(std::format("no planet is called {}", id));
  try {
    return parsePlanet(*text);
  } catch(const std::exception& e) {
    return std::unexpected(std::format("the planet {}: {}", id, e.what()));
  }
}

scene::Backdrop withFile(scene::Backdrop backdrop, const PlanetFile& file) {
  backdrop.seed     = file.seed.value_or(backdrop.seed);
  backdrop.radiusKm = file.radius.value_or(backdrop.radiusKm);
  backdrop.sea      = file.sea.value_or(backdrop.sea);
  backdrop.relief   = file.relief.value_or(backdrop.relief);
  return backdrop.held();
}

Spec planetSpec(const scene::Backdrop& backdrop, std::shared_ptr<const Features> placed, double clearing) {
  return {.seed     = backdrop.seed,
          .radius   = backdrop.radiusKm * kMetresAKm,
          .sea      = backdrop.sea,
          .relief   = backdrop.relief,
          .clearing = clearing,
          .features = std::move(placed)};
}

double levelFor(std::optional<double> reach) {
  if(!reach)
    return kClearing;
  return std::max(kClearing, kClearingStep * std::ceil((*reach + kClearingMargin) / kClearingStep));
}

std::optional<double> standingReach(const scene::RenderScene& scene, double floor, const SkinnedPart& skinned) {
  std::optional<double>  reach;
  std::vector<glm::vec3> placed;  // a vertex set as one placement places it, over the floor
  for(const scene::Placement& p : scene.placements) {
    if(p.prop == 0 || p.part >= scene.parts.size() || (skinned && skinned(p.prop, p.modelPart)))
      continue;
    const scene::Part& part = scene.parts[p.part];
    if(part.vertices >= scene.vertices.size())
      continue;
    const scene::Vertices& v = scene.vertices[part.vertices];
    if(v.posed)
      continue;  // a skin's, whatever placed it
    // its vertices placed, and their box: all of it under the floor, over what levels the land or no
    // further out than what was found, and its triangles needn't be gone through
    placed.resize(v.positions.size());
    glm::vec3 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
    for(size_t i = 0; i < v.positions.size(); ++i) {
      placed[i] = glm::vec3(p.toWorld * glm::vec4(v.positions[i], 1.0f)) - glm::vec3(0.0f, float(floor), 0.0f);
      lo        = glm::min(lo, placed[i]);
      hi        = glm::max(hi, placed[i]);
    }
    if(placed.empty() || hi.y < 0.0f || double(lo.y) > kOverhead)
      continue;
    const double furthest =
        std::hypot(double(std::max(std::abs(lo.x), std::abs(hi.x))), double(std::max(std::abs(lo.z), std::abs(hi.z))));
    if(reach && furthest <= *reach)
      continue;
    const std::span<const uint32_t> indices(part.indices.data(), part.indices.size());
    for(size_t t = 0; t + 2 < indices.size(); t += 3) {
      if(indices[t] >= placed.size() || indices[t + 1] >= placed.size() || indices[t + 2] >= placed.size())
        continue;
      const glm::vec3& a = placed[indices[t]];
      const glm::vec3& b = placed[indices[t + 1]];
      const glm::vec3& c = placed[indices[t + 2]];
      if(std::max({a.y, b.y, c.y}) < 0.0f || double(std::min({a.y, b.y, c.y})) > kOverhead)
        continue;  // under the floor, or far over anything that grows
      // the furthest of it on the plan is a corner
      for(const glm::vec3* q : {&a, &b, &c})
        reach = std::max(reach.value_or(0.0), std::hypot(double(q->x), double(q->z)));
    }
  }
  return reach;
}

std::vector<Spot> goToSpots(const World& w, const Settlement* settlement) {
  const glm::dvec3      site = w.frame.site;
  std::set<std::string> seen;  // a region and a feature of one name are one place to go
  const auto add = [&](std::vector<Spot>& to, const std::string& name, std::string kind, const glm::dvec3& d) {
    if(name.empty() || !seen.insert(lower(name)).second)
      return;
    to.push_back({.name     = name,
                  .kind     = std::move(kind),
                  .at       = latitudeLongitudeOf(d),
                  .distance = std::acos(std::clamp(glm::dot(d, site), -1.0, 1.0)) * w.spec.radius});
  };
  // what the planet file names: its places, its regions and its land's features
  std::vector<Spot> named;
  if(settlement) {
    for(const NamedPlace& place : settlement->named)
      add(named, place.name, "place", place.at);
    for(const PlacesRegion& region : settlement->regions)
      add(named, region.name, "region", middleOf(region.shape));
  }
  if(w.spec.features)
    for(const Feature& f : w.spec.features->list)
      add(named, f.name, featureName(f.kind), middleOf(f));
  std::ranges::stable_sort(named, [](const Spot& a, const Spot& b) { return a.distance < b.distance; });

  std::vector<Spot> nearest;
  for(const Ground& g : nearestGrounds(w, site, kSpotsSweep * w.spec.radius, kSpotsNear))
    add(nearest, groundName(g.what), "ground", g.direction);

  std::vector<Spot> spots{{.name = "where the figures stand", .kind = "home", .at = latitudeLongitudeOf(site)}};
  spots.insert(spots.end(), named.begin(), named.end());
  spots.insert(spots.end(), nearest.begin(), nearest.end());
  return spots;
}

std::string spotLabel(const Spot& spot) {
  std::string name = spot.name;
  if(!name.empty())
    name[0] = char(std::toupper(static_cast<unsigned char>(name[0])));
  if(spot.kind == "home")
    return name;
  const double d   = spot.distance;
  const auto   far = d >= kWholeKmFrom ? std::format("{} km", std::lround(d / kMetresAKm)) :
                     d >= kKmFrom      ? std::format("{:.1f} km", d / kMetresAKm) :
                                         std::format("{} m", std::lround(d));
  return std::format("{} · {}", name, far);
}

View goToView(const World& w, const Spot& spot) {
  View view;
  if(spot.kind == "home") {
    view.eye    = kHomeEye;
    view.target = kHomeTarget;
  } else {
    // over the point, looking north and down to the ground ahead
    const glm::dvec3 d     = directionOf(spot.at.x, spot.at.y);
    const Sample     under = sample(w, d, 1.0);
    const double     level = std::max({under.elevation, under.water, 0.0});  // over the ground, a lake or the sea
    glm::dvec3       north = glm::dvec3(0.0, 1.0, 0.0) - d * d.y;
    if(glm::length(north) < 1e-6)
      north = glm::dvec3(1.0, 0.0, 0.0) - d * d.x;
    north       = glm::normalize(north);
    view.eye    = toScene(w, d, level + kGoToOver);
    view.target = toScene(w, glm::normalize(d + north * (kGoToAhead / w.spec.radius)), level);
  }
  view.up = viewUp(w, view.eye);
  return view;
}

MapMarks mapMarks(const World& w, const PlanetFile* file) {
  MapMarks marks;
  if(w.spec.features)
    for(const Feature& f : w.spec.features->list)
      marks.features.push_back({.kind    = featureName(f.kind),
                                .name    = f.name,
                                .from    = latitudeLongitudeOf(f.from),
                                .to      = latitudeLongitudeOf(f.to),
                                .widthKm = f.width / kMetresAKm});
  if(file) {
    for(const PlacesRegion& r : file->settlement.regions)
      marks.regions.push_back({.name    = r.name,
                               .from    = latitudeLongitudeOf(r.shape.from),
                               .to      = latitudeLongitudeOf(r.shape.to),
                               .widthKm = r.shape.width / kMetresAKm,
                               .amount  = r.amount});
    for(const NamedPlace& p : file->settlement.named)
      marks.places.push_back({.at = latitudeLongitudeOf(p.at), .kind = p.kind, .name = p.name});
  }
  return marks;
}

std::string formatLatLon(glm::dvec2 at, double degreesAPixel) {
  const int places = std::clamp(int(std::ceil(-std::log10(std::max(degreesAPixel, 1e-6)))), kLeastPlaces, kMostPlaces);
  const double lon = at.y - kTurnDeg * std::round(at.y / kTurnDeg);
  return std::format("[{:.{}f}, {:.{}f}]", at.x, places, lon, places);
}

}  // namespace fv::world
