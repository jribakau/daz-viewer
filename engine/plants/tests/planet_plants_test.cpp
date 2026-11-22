#include "engine/plants/garden.hpp"
#include "engine/plants/planet_plants.hpp"
#include "engine/plants/tests/kit_fixture.hpp"
#include "engine/world/planet.hpp"
#include "engine/world/stream.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace fv::plants {
namespace {

namespace W = fv::world;

/// A small planet with a base map, made once for these tests
const W::World& planet() {
  static const W::World w = W::make({.seed = 3}, W::Making{.map = 128});
  return w;
}

/// The quad at `level` holding the figures' site
W::Quad siteQuad(const W::World& w, uint8_t level) {
  const W::FacePoint p     = W::locate(w.frame.site);
  const auto         cells = double(uint64_t(1) << level);
  return {p.face, level, uint32_t(std::clamp((p.u + 1.0) * 0.5 * cells, 0.0, cells - 1.0)),
          uint32_t(std::clamp((p.v + 1.0) * 0.5 * cells, 0.0, cells - 1.0))};
}

/// Every role's three variants
std::vector<uint32_t> threeOfEach() {
  return std::vector<uint32_t>(kStandingRoles.size(), 3u);
}

TEST(PlantsPlanet, ARolesReachSeesFewerOfItTheThickerItGrows) {
  const Reach sparse = reachOf("tree", 1e-6), thick = reachOf("tree", 0.05);
  EXPECT_EQ(sparse.all, sparse.most);
  EXPECT_LT(thick.all, sparse.all);
  EXPECT_GE(thick.all, 350.0);
  EXPECT_DOUBLE_EQ(thick.of(0.0), thick.most);
  EXPECT_GT(thick.of(0.01), thick.of(0.5));
  EXPECT_GE(thick.of(1.0), thick.all - 1e-9);
  // the undergrowth is seen for some hundreds of metres, a tree for kilometres
  EXPECT_LT(reachOf("shrub", 0.01).most, reachOf("tree", 0.01).most);
  // a plant grows in over the last of its reach
  EXPECT_EQ(grownAt(1000.0, 500.0), 0.0f);
  EXPECT_EQ(grownAt(10.0, 500.0), 1.0f);
  EXPECT_GT(grownAt(450.0, 500.0), 0.0f);
  EXPECT_LT(grownAt(450.0, 500.0), 1.0f);
}

TEST(PlantsPlanet, APlantIsTheSamePlantWhicheverQuadHoldsIt) {
  const W::World& w      = planet();
  const uint8_t   finest = W::finestLevel(w);
  // the quads two levels under one over the finest are the finest, which hold every plant on them; the one
  // over them holds the largest only, each of them among theirs (on the plan: a coarser quad's ground lies
  // a little otherwise)
  const W::Quad q        = siteQuad(w, uint8_t(finest - 2));
  const auto    variants = threeOfEach();
  const auto    placesOf = [&](const W::Quad& quad) {
    std::vector<glm::vec2> out;
    for(const Stand& s : standing(w, quad, glm::dvec3(0.0), variants))
      for(const glm::mat4& m : s.places)
        out.emplace_back(m[3].x, m[3].z);
    return out;
  };
  EXPECT_EQ(heldFrom(w, {q.face, finest, 0, 0}), 0.0);
  std::vector<glm::vec2> children;
  for(const W::Quad& child : W::children(q))
    for(const W::Quad& grandchild : W::children(child))
      for(const glm::vec2& p : placesOf(grandchild))
        children.push_back(p);
  const std::vector<glm::vec2> parent = placesOf(q);
  EXPECT_LE(parent.size(), children.size());
  for(const glm::vec2& p : parent)
    EXPECT_TRUE(std::ranges::any_of(children, [&](const glm::vec2& c) { return glm::distance(c, p) < 0.05f; }));
  // and the same every time
  EXPECT_EQ(placesOf(q), parent);
}

TEST(PlantsPlanet, NothingWithAPlaceStandsWhereTheFiguresDo) {
  const W::World& w = planet();
  const W::Quad   q = siteQuad(w, W::finestLevel(w));
  for(const Stand& s : standing(w, q, glm::dvec3(0.0), threeOfEach())) {
    ASSERT_EQ(s.places.size(), s.reach.size());
    EXPECT_TRUE(std::ranges::is_sorted(s.reach, std::greater<>())) << "the furthest seen first";
    for(const glm::mat4& m : s.places)
      EXPECT_GT(glm::length(glm::vec2(m[3].x, m[3].z)), float(W::kClearing));
  }
  // nothing at all without the kit's variants, or at no density
  EXPECT_TRUE(standing(w, q, glm::dvec3(0.0), std::vector<uint32_t>(kStandingRoles.size(), 0u)).empty());
  EXPECT_TRUE(standing(w, q, glm::dvec3(0.0), threeOfEach(), 0.0).empty());
}

TEST(PlantsPlanet, AFarWoodsTreesNotDrawnAreItsCanopy) {
  const W::World& w = planet();
  Canopy          canopy;
  for(size_t r = 0; r < kStandingRoles.size(); r++)
    if(isTree(kStandingRoles[r])) {
      canopy.height[r] = 8.0f;
      canopy.crown[r]  = 2.0f;
    }
  // the finest quads draw every tree: no canopy
  EXPECT_FALSE(canopyLift(w, siteQuad(w, W::finestLevel(w)), canopy));
  // a coarse one stands its trees as a canopy where they grow: somewhere on the planet a lift
  const W::Quad coarse = siteQuad(w, 4);
  const auto    lift   = canopyLift(w, coarse, canopy);
  ASSERT_TRUE(lift);
  float highest = 0.0f;
  for(int i = 0; i < 400; i++) {
    const glm::dvec3 d = W::direction(coarse.face, -1.0 + 2.0 * (i % 20 + 0.5) / 20.0, -1.0 + 2.0 * (i / 20 + 0.5) / 20.0);
    const W::Sample s = W::sample(w, d, 100.0);
    const W::Lift   l = lift(d, s, 100.0);
    EXPECT_GE(l.share, 0.0f);
    EXPECT_LE(l.share, 1.0f);
    highest = std::max(highest, l.height);
  }
  EXPECT_LE(highest, 8.0f * 2.4f);
}

TEST(PlantsPlanet, ItsGrassIsTiledByItsBiomesRoundWhereOneLooks) {
  const W::World&             w     = planet();
  const std::vector<TileKind> kinds = tileKinds(w);
  // each grass's three levels, and the meadow's and the forest's drifts
  EXPECT_EQ(kinds.size(), 4u * kGrassLevels + 4u);
  GrassWas                        was;
  const std::array<glm::dvec3, 2> foci{glm::dvec3(0.0), glm::dvec3(20.0, 1.7, 0.0)};
  const std::vector<GrassTile>    tiles = grassTiles(w, foci, kinds, was);
  EXPECT_TRUE(std::ranges::is_sorted(tiles));
  EXPECT_EQ(std::ranges::adjacent_find(tiles), tiles.end()) << "none twice";
  for(const GrassTile& t : tiles)
    ASSERT_LT(t.kind, kinds.size());
  // asked again, the same, its grounds looked up once
  const size_t grounds = was.grounds.size();
  EXPECT_EQ(grassTiles(w, foci, kinds, was), tiles);
  EXPECT_EQ(was.grounds.size(), grounds);
  // a tile lies on the ground, leaning as it does, stretched to its square
  for(const GrassTile& t : tiles) {
    const GrassPlace place = grassPlace(w, t, kinds[t.kind]);
    EXPECT_GT(place.level, 0.0f);
    EXPECT_NEAR(place.scale.y, 1.0f, 1e-6f);
    EXPECT_NEAR(place.scale.x, 1.0f, 0.2f);
  }
}


// samples/00.fvscene's planet (resources/planets/home.json, which FV_PLANET_FILES names the folder of) planted
// with the real kit (FV_BACKDROP_KIT): the planet's plants read and their tiles made, the planet baked, and its
// first cut round the figures made with what stands on it, each timed
TEST(PlantsPlanet, TheHomePlanetIsPlanted) {
  const std::filesystem::path kitFolder = test::environment("FV_BACKDROP_KIT"), planets = test::environment("FV_PLANET_FILES");
  if(kitFolder.empty() || planets.empty())
    GTEST_SKIP() << "FV_BACKDROP_KIT names the kit's folder and FV_PLANET_FILES resources/planets";
  using Clock        = std::chrono::steady_clock;
  const auto msSince = [](Clock::time_point at) {
    return std::chrono::duration<double, std::milli>(Clock::now() - at).count();
  };
  const auto kit = readKitList(kitFolder);
  ASSERT_TRUE(kit);
  auto                                           started = Clock::now();
  std::vector<std::shared_ptr<const PlantModel>> models;
  for(const KitPlant& plant : kit->plants)
    if(plant.role != kGrownRole) {
      auto read = readPlant(plant);
      ASSERT_TRUE(read) << read.error();
      models.push_back(std::make_shared<const PlantModel>(std::move(*read)));
    }
  Garden garden = gardenOf(models);
  std::printf("the planet's %zu plants read in %.0f ms, one after another: %.0f MB of meshes, %.0f MB of images\n",
              models.size(), msSince(started), double(garden.meshBytes()) / 1e6, double(garden.imageBytes()) / 1e6);
  const auto file = W::readPlanetFile(planets, "home");
  ASSERT_TRUE(file) << file.error();
  scene::Backdrop backdrop;
  backdrop.kind   = scene::Backdrop::Kind::Planet;
  backdrop.planet = "home";
  started         = Clock::now();
  W::World w =
      W::make(W::planetSpec(W::withFile(backdrop, *file), std::make_shared<const W::Features>(file->features), W::kClearing));
  std::printf("the home planet (%.0f km) baked in %.0f ms\n", w.spec.radius / 1000.0, msSince(started));
  w.planted = w.canopied            = true;
  started                           = Clock::now();
  const std::vector<TileKind> kinds = tileKinds(w);
  for(const TileKind& kind : kinds)
    addTile(garden, kind.cover, w.spec.seed);
  std::printf("its %zu tiles' meshes made in %.0f ms: %.0f MB of meshes in all\n", kinds.size(), msSince(started),
              double(garden.meshBytes()) / 1e6);
  // its first cut round the figures, each quad with its stands
  std::vector<uint32_t> variants(kStandingRoles.size(), 0);
  Canopy                canopy;
  for(size_t r = 0; r < kStandingRoles.size(); r++)
    if(const auto* of = garden.variantsOf(std::string(kStandingRoles[r]), std::string(drawnAs(kStandingRoles[r])))) {
      variants[r] = uint32_t(of->size());
      for(const Garden::Variant& v : *of) {
        canopy.height[r] += v.height / float(of->size());
        canopy.crown[r] += v.halfWidth / float(of->size());
      }
    }
  const auto world = std::make_shared<const W::World>(std::move(w));
  W::Stream  stream(world);
  stream.follow(glm::dvec3(0.0, 1.7, 0.0), 0.0);
  started             = Clock::now();
  uint64_t     plants = 0;
  size_t       quads  = 0;
  W::ChunkPlan plan;
  plan.lift = [&](const W::World& on, const W::Quad& q) { return canopyLift(on, q, canopy); };
  plan.extra = [&](const W::World& on, const W::Quad& q, const W::ChunkMesh& ground) -> std::shared_ptr<const W::ChunkExtra> {
    uint64_t count = 0;
    for(const Stand& s : standing(on, q, ground.centre, variants, 1.0, &ground))
      count += s.places.size();
    plants += count;
    return nullptr;
  };
  for(std::vector<W::Quad> ask = stream.wanted(); !ask.empty(); ask = stream.wanted()) {
    std::vector<W::Chunk> chunks;
    for(const W::Quad& q : ask)
      chunks.push_back(W::makeChunk(*world, q, plan));
    quads += chunks.size();
    stream.land(std::move(chunks));
  }
  std::printf("its first cut of %zu quads made with %llu plants standing on them in %.0f ms, on one thread\n", quads,
              (unsigned long long)plants, msSince(started));
  EXPECT_GT(plants, 0u);
}

}  // namespace
}  // namespace fv::plants
