// A planet's base map (src/fv_world_map.hpp): the cube's grids across their edges, water that all
// runs down to the sea or a lake, rivers whose levels never rise and whose beds lie under their
// water, and the same map for a seed however many threads bake it.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include <gtest/gtest.h>

#include "engine/world/parallel.hpp"

#include "engine/world/base_map.hpp"

namespace {

namespace W = fv::world;

constexpr double kPi = 3.14159265358979323846;

// A small map: what the tests ask of it holds at any size
constexpr uint32_t kCells = 128;

const W::World& planet() {
  static const W::World w = W::make({}, {.map = kCells});
  return w;
}

glm::dvec3 spread(uint32_t i, uint32_t count) {
  const double y   = 1.0 - 2.0 * (double(i) + 0.5) / double(count);
  const double r   = std::sqrt(std::max(1.0 - y * y, 0.0));
  const double phi = double(i) * 2.399963229728653;
  return {r * std::cos(phi), y, r * std::sin(phi)};
}

}  // namespace

TEST(WorldMapGrid, ACellsNeighboursAreBesideItAcrossTheCubesEdgesToo) {
  const W::CubeGrid g(16);
  const double      cell = 0.5 * kPi / 16.0;  // radians, the largest
  int               none = 0;
  for(uint32_t c = 0; c < g.count(); c++) {
    uint32_t nb[8];
    g.around(c, nb);
    for(int k = 0; k < 8; k++) {
      if(nb[k] == W::CubeGrid::kNone) {
        none++;
        continue;
      }
      ASSERT_LT(nb[k], g.count());
      EXPECT_NE(nb[k], c);
      // beside it: no further than a cell's diagonal (by a corner a cell is a rhombus, with a long one)
      EXPECT_LT(glm::length(g.centre(nb[k]) - g.centre(c)), 1.7 * cell) << c << " " << k;
      // and it is its neighbour's neighbour
      uint32_t back[8];
      g.around(nb[k], back);
      EXPECT_NE(std::find(back, back + 8, c), back + 8) << c << " " << k;
    }
    // no neighbour twice
    std::set<uint32_t> distinct(nb, nb + 8);
    distinct.erase(W::CubeGrid::kNone);
    EXPECT_GE(distinct.size(), 7U);
  }
  // at each of the cube's eight corners three cells meet, each short of one diagonal neighbour
  EXPECT_EQ(none, 24);
}

TEST(WorldMapGrid, AGutterHoldsTheFaceBeyond) {
  const W::CubeGrid  g(16);
  std::vector<float> cells(g.count()), padded;
  for(uint32_t c = 0; c < g.count(); c++)
    cells[c] = float(c);
  g.pad(cells, padded, false, -1.0F);
  for(uint8_t face = 0; face < 6; face++)
    for(int j = -W::kMapGutter; j < 16 + W::kMapGutter; j++)
      for(int i = -W::kMapGutter; i < 16 + W::kMapGutter; i++) {
        uint32_t c = 0;
        if(g.cell(face, i, j, c))
          EXPECT_EQ(padded[g.padded(face, i, j)], cells[c]);
        else
          EXPECT_EQ(padded[g.padded(face, i, j)], -1.0F);
      }
  // a direction's place on the grid is its cell's
  for(uint32_t c = 0; c < g.count(); c += 7) {
    const W::MapPoint p = g.at(g.centre(c));
    EXPECT_EQ(g.index(p.face, uint32_t(std::lround(p.x)), uint32_t(std::lround(p.y))), c);
    EXPECT_NEAR(p.x, std::round(p.x), 1e-6);
  }
}

TEST(WorldMapGrid, ItsCellsByThePlanetsSize) {
  EXPECT_EQ(W::mapCells(2000.0), 64U);
  EXPECT_EQ(W::mapCells(20000.0), 512U);
  EXPECT_EQ(W::mapCells(100000.0), 1024U);
}

TEST(WorldMapBake, AllTheLandsWaterRunsDownToTheSeaOrALake) {
  const W::BaseMap& m = *planet().base;
  ASSERT_EQ(m.grid.cells(), kCells);
  const uint32_t count = m.grid.count();
  uint32_t       land = 0, ends = 0;
  for(uint32_t c = 0; c < count; c++) {
    if(m.kind[c] == W::eMapSea)
      continue;
    land++;
    EXPECT_GT(m.flow[c], 0.0F);
    const uint32_t to = m.down[c];
    if(to == W::CubeGrid::kNone) {
      ends++;  // (a lake's hollow with no way out, which is rare; never the land itself)
      EXPECT_NE(m.kind[c], W::eMapLand) << c;
      continue;
    }
    if(m.kind[to] == W::eMapSea)
      continue;
    // downhill, where both are worn ground (a lake's hollow drains over its brim), and into no less water
    if(m.kind[c] == W::eMapLand && m.kind[to] == W::eMapLand)
      EXPECT_GT(m.height[c], m.height[to]) << c;
    EXPECT_GE(m.flow[to], m.flow[c] * 0.999F) << c;
  }
  ASSERT_GT(land, count / 5);
  EXPECT_LT(ends, 8U);
  // followed down, every way ends: at the sea, or in a lake
  for(uint32_t c = 0; c < count; c += 13) {
    uint32_t at = c, steps = 0;
    while(m.kind[at] != W::eMapSea && m.down[at] != W::CubeGrid::kNone && steps < count) {
      at = m.down[at];
      steps++;
    }
    EXPECT_LT(steps, count);
  }
}

TEST(WorldMapBake, TheWearCutsValleysAndKeepsTheShore) {
  const W::BaseMap& m = *planet().base;
  // against the land the stages make by themselves (those before the map, as make has them while it
  // bakes)
  W::World bare = W::make({}, {.base = false});
  bare.stages.resize(4);
  uint32_t lower = 0, land = 0;
  for(uint32_t c = 0; c < m.grid.count(); c++) {
    const double before = W::sample(bare, m.grid.centre(c), W::kMapLandFootprint * m.cell).elevation;  // (as the bake samples it)
    // what was sea is sea, what was land is land
    EXPECT_EQ(before <= 0.0, m.kind[c] == W::eMapSea) << c;
    if(m.kind[c] == W::eMapSea)
      continue;
    land++;
    EXPECT_GT(m.height[c], 0.0F);
    lower += double(m.height[c]) < before - 5.0;
  }
  // a fair share of the land is worn down by more than a few metres
  EXPECT_GT(lower, land / 10);
}

// A valley's floor is filled where its river runs: the land only rises for it, and what rises is the
// low, level ground of the valleys' bottoms; by the sea a river's floor comes down to it. (That all of
// it still drains, AllTheLandsWaterRunsDownToTheSeaOrALake says of the planet with its floors.)
TEST(WorldMapBake, AValleysFloorIsFilledFlat) {
  const W::BaseMap& with = *planet().base;
  const W::World    bare = W::make({}, {.map = kCells, .floors = false});
  const W::BaseMap& wear = *bare.base;
  ASSERT_EQ(with.grid.count(), wear.grid.count());
  uint32_t land = 0, raised = 0;
  double   slopeAll = 0.0, slopeRaised = 0.0;
  for(uint32_t c = 0; c < with.grid.count(); c++) {
    EXPECT_EQ(with.kind[c], wear.kind[c]) << c;
    if(with.kind[c] != W::eMapLand)
      continue;
    land++;
    const double up = double(with.height[c]) - double(wear.height[c]);
    EXPECT_GE(up, 0.0) << c;
    // (the wear's way down: the floors were laid along it)
    const uint32_t to = wear.down[c];
    if(to != W::CubeGrid::kNone && wear.kind[to] == W::eMapSea)
      EXPECT_LE(up, 0.5 * double(wear.height[c]) + 1e-3) << c;
    const uint32_t next = with.down[c];
    if(next == W::CubeGrid::kNone || with.kind[next] != W::eMapLand)
      continue;
    const double slope = std::max(double(with.height[c] - with.height[next]), 0.0) / with.cell;
    slopeAll += slope;
    if(up > 1.0) {
      raised++;
      slopeRaised += slope;
    }
  }
  ASSERT_GT(land, 1000U);
  EXPECT_GT(raised, land / 100);
  EXPECT_LT(raised, land / 3);
  EXPECT_LT(slopeRaised / double(raised), 0.5 * slopeAll / double(land));
}

TEST(WorldMapBake, ARiversLevelNeverRisesOnItsWay) {
  const W::BaseMap& m = *planet().base;
  ASSERT_GT(m.pieces.size(), 50U);
  for(const W::RiverPiece& p : m.pieces) {
    for(int k = 1; k < W::kRiverLevels; k++)
      EXPECT_GE(p.level[k - 1], p.level[k]);
    EXPECT_GE(p.level[W::kRiverLevels - 1], 0.0F);
    for(int k = 0; k < 3; k++) {
      EXPECT_GT(p.half[k], 0.0F);
      EXPECT_LE(p.half[k], 0.41F * float(m.cell));
    }
    // a stretch is no longer than the lookup's window reaches: a cell and its neighbour's, and how
    // far a river's point strays in each
    EXPECT_NEAR(glm::length(p.b), 1.0, 1e-9);
    EXPECT_LT(glm::length(p.a - p.b) * planet().spec.radius, 2.2 * m.cell);
    EXPECT_LT(glm::length(p.c - p.b) * planet().spec.radius, 2.2 * m.cell);
  }
}

TEST(WorldMapBake, TheSameHoweverManyThreadsBakeIt) {
  const W::World&                   w = planet();
  const W::BaseMap&                 a = *w.base;
  std::shared_ptr<const W::BaseMap> b;
  {
    // (the stages before the map, as make has them while it bakes)
    W::World first = W::make({}, {.base = false});
    first.stages.resize(4);
    W::Serial serial;
    b = W::bake(first, kCells);
  }
  ASSERT_TRUE(b);
  EXPECT_EQ(a.height, b->height);
  EXPECT_EQ(a.flow, b->flow);
  EXPECT_EQ(a.rain, b->rain);
  EXPECT_EQ(a.pieces.size(), b->pieces.size());
  EXPECT_EQ(a.lakes, b->lakes);
}

TEST(WorldMapBake, StoppedItLeavesNoMap) {
  std::atomic<bool> stop{true};
  const W::World    w = W::make({}, {.map = kCells, .stop = &stop});
  EXPECT_FALSE(w.base);
}

TEST(WorldMapWater, ARiversBedLiesUnderItsWaterAndItsBanksOverIt) {
  const W::World&   w    = planet();
  const W::BaseMap& m    = *w.base;
  int               wide = 0, wet = 0, banks = 0, dryBanks = 0;
  for(size_t k = 0; k < m.pieces.size(); k += 3) {
    const W::RiverPiece& p = m.pieces[k];
    if(p.half[1] < 3.0F)
      continue;
    wide++;
    const glm::dvec3 mid = W::riverMiddleAt(p, 0.5, w.spec.radius);  // (its water swings off its curve)
    const W::Sample  s   = W::sample(w, mid, 1.0);
    if(s.inland.lake > 0.0)
      continue;  // where a river meets a lake the lake's water is over both
    // in the river's middle the ground is its bed, under its water
    EXPECT_TRUE(s.inland.river);
    EXPECT_LT(s.shore, 0.0F);
    wet += s.water > s.elevation + 0.3;
    // the water's mesh is at that level there
    EXPECT_EQ(W::waterLevel(w, mid, 1.0), std::max(s.water, 0.0));
    // and past its banks no water lies on the ground
    const glm::dvec3 side = glm::normalize(glm::cross(p.c - p.a, mid));
    const double     past = double(p.half[1]) + 1.3 * s.inland.bank;
    const W::Sample  out  = W::sample(w, glm::normalize(mid + side * (past / w.spec.radius)), 1.0);
    if(out.inland.any() || out.elevation < 0.0)
      continue;  // another river, a lake, the sea
    banks++;
    dryBanks += !(out.water > out.elevation);
  }
  ASSERT_GT(wide, 20);
  EXPECT_GT(wet, wide * 8 / 10);
  ASSERT_GT(banks, 5);
  EXPECT_EQ(dryBanks, banks);
}

// Walking out from a river's water over its banks and past its reach, the land has no step: what the
// river does to it, and what eases in by it (the bumps, the wet ground's biomes), ends gradually
TEST(WorldMapWater, TheLandHasNoStepWhereARiversReachEnds) {
  const W::World&   w      = planet();
  const W::BaseMap& m      = *w.base;
  const double      R      = w.spec.radius;
  int               walked = 0;
  double            worst  = 0.0;
  for(size_t k = 0; k < m.pieces.size(); k += 5) {
    const W::RiverPiece& p = m.pieces[k];
    const glm::dvec3     d = W::riverMiddleAt(p, 0.5, R), side = glm::normalize(glm::cross(d, p.c - p.a));
    if(W::riverLevelAt(p, 0.5) < 3.0 || !std::isfinite(side.x))
      continue;
    double              last  = 0.0;
    bool                clear = true;
    std::vector<double> steps;
    for(double x = 0.0; x <= double(p.half[1]) + m.cell && clear; x += 0.5) {
      const W::Sample s = W::sample(w, glm::normalize(d + side * (x / R)), 0.5);
      clear             = s.inland.lake <= 0.0 && s.elevation > 0.0;
      if(x > 0.0)
        steps.push_back(std::abs(s.elevation - last));
      last = s.elevation;
    }
    if(!clear)
      continue;  // (into a lake or the sea)
    walked++;
    for(const double step : steps)
      worst = std::max(worst, step);
  }
  ASSERT_GT(walked, 30);
  // (half a metre's walk up a cliff's face climbs a few metres; a step was the gullies' depth, tens)
  EXPECT_LT(worst, 4.0);
}

// A river's water lies in its land: under it nowhere by more than a few metres, and seldom with the
// land past both its banks under it (on a bank of its own, as a canal on a dyke is)
TEST(WorldMapRivers, ARiverRunsInItsLandAndNotOnABankOfItsOwn) {
  const W::World&   w      = planet();
  const W::BaseMap& m      = *w.base;
  const double      R      = w.spec.radius;
  int               looked = 0, raised = 0, onBanks = 0;
  for(size_t k = 0; k < m.pieces.size(); k++) {
    const W::RiverPiece& p = m.pieces[k];
    for(const double t : {0.1, 0.5, 0.9}) {
      const double level = W::riverLevelAt(p, t);
      if(level < 3.0)
        continue;
      const glm::dvec3 d = W::riverMiddleAt(p, t, R), way = W::riverMiddleAt(p, std::min(t + 0.05, 1.0), R)
                                                            - W::riverMiddleAt(p, std::max(t - 0.05, 0.0), R);
      const glm::dvec3 side = glm::normalize(glm::cross(d, way));
      if(!std::isfinite(side.x) || W::sample(w, d, 1.0).inland.lake > 0.0)
        continue;
      looked++;
      raised += W::sampleWithout(w, d, 1.0, "water").elevation < level - 3.0;
      const double past = (1.2 * double(p.half[1]) + 20.0) / R;
      onBanks += W::sample(w, glm::normalize(d + side * past), 1.0).elevation < level - 2.0
                 && W::sample(w, glm::normalize(d - side * past), 1.0).elevation < level - 2.0;
    }
  }
  ASSERT_GT(looked, 300);
  EXPECT_LT(raised, looked / 50) << looked;
  EXPECT_LT(onBanks, looked / 12) << looked;
}

// On a gentle floor a river meanders: its water swings off its curve, no further than its stretch
// lets it; a steep one runs straight
TEST(WorldMapRivers, AGentleRiverMeandersAndASteepOneRunsStraight) {
  const W::World&   w      = planet();
  const W::BaseMap& m      = *w.base;
  const double      R      = w.spec.radius;
  int               rivers = 0, meandering = 0, steep = 0;
  double            furthest = 0.0;
  for(const W::RiverPiece& p : m.pieces) {
    if(p.level[W::kRiverLevels - 1] < 3.0F)
      continue;
    rivers++;
    const double length = glm::length(p.c - p.a) * R;
    if(length > 1.0 && (p.level[0] - p.level[W::kRiverLevels - 1]) / length > 0.05) {
      steep++;
      EXPECT_EQ(p.wander[1], 0.0F);
    }
    if(p.wander[1] <= 0.0F)
      continue;
    meandering++;
    for(const double t : {0.25, 0.5, 0.75}) {
      const double s = 1.0 - t, off = glm::length(W::riverMiddleAt(p, t, R)
                                                  - glm::normalize(p.a * (s * s) + p.b * (2.0 * s * t) + p.c * (t * t)))
                                      * R;
      EXPECT_LE(off, 1.1 * std::max({p.wander[0], p.wander[1], p.wander[2]}) + 0.5);
      furthest = std::max(furthest, off);
    }
  }
  ASSERT_GT(rivers, 100);
  EXPECT_GT(steep, 0);
  EXPECT_GT(meandering, rivers / 20) << rivers;
  EXPECT_GT(furthest, 3.0);
}

TEST(WorldMapWater, WaterLiesOnTheGroundOnlyWhereARiverOrALakeIs) {
  const W::World& w     = planet();
  int             under = 0;
  for(uint32_t i = 0; i < 40000; i++) {
    const glm::dvec3 d = spread(i, 40000);
    for(const double footprint : {1.0, 8.0, 64.0}) {
      const W::Sample s = W::sample(w, d, footprint);
      EXPECT_EQ(W::waterLevel(w, d, footprint), std::max(s.water, 0.0));
      if(s.water > s.elevation && s.elevation > 0.0) {
        under++;
        // in the water, or within what draws the sample of its edge
        EXPECT_LT(s.shore, 0.5F + 2.0F * float(footprint))
            << i << " water " << s.water << " ground " << s.elevation << " river " << s.inland.river << " level "
            << s.inland.riverLevel << " half " << s.inland.riverHalf << " bank " << s.inland.bank << " lake "
            << s.inland.lake << " lakeLevel " << s.inland.lakeLevel;
      }
    }
  }
  EXPECT_GT(under, 0);
}

TEST(WorldMapWater, ALakeIsLevelAndHeldInByItsShore) {
  // some planet of a few has a lake
  for(const int seed : {1, 2, 3, 4}) {
    const W::World    held = seed == 1 ? W::World{} : W::make({.seed = seed}, {.map = kCells});
    const W::World&   w    = seed == 1 ? planet() : held;
    const W::BaseMap& m    = *w.base;
    if(m.lakes == 0)
      continue;
    int in = 0, under = 0;
    for(uint32_t c = 0; c < m.grid.count(); c++) {
      if(m.kind[c] != W::eMapLake)
        continue;
      // a lake's cells are under its level on the map
      const float level = m.lake[m.grid.padded(uint8_t(c / (kCells * kCells)), int(c % kCells), int((c / kCells) % kCells))];
      ASSERT_GT(level, 0.0F);
      EXPECT_LT(m.height[c], level);
      // and on the ground its water is at that level (the ground's fine relief may stand out of it)
      const W::Sample s = W::sample(w, m.grid.centre(c), 4.0);
      EXPECT_NEAR(s.inland.lakeLevel, double(level), 1e-3);
      EXPECT_GE(s.water, double(level) - 1e-3);
      in++;
      under += s.water > s.elevation;
      // round it, out of its cells, the ground stands over that level
      uint32_t nb[8];
      m.grid.around(c, nb);
      for(int k = 0; k < 8; k += 2) {
        if(nb[k] == W::CubeGrid::kNone || m.kind[nb[k]] == W::eMapLake)
          continue;
        const glm::dvec3 out = glm::normalize(m.grid.centre(c) * -0.25 + m.grid.centre(nb[k]) * 1.25);
        const W::Sample  o   = W::sample(w, out, 4.0);
        if(o.inland.river || o.inland.lake > 0.3 || o.elevation < 0.0)
          continue;  // where it spills, or another cell of it beyond
        EXPECT_FALSE(o.water > o.elevation) << c;
      }
    }
    ASSERT_GT(in, 0);
    EXPECT_GT(under, in / 2);
    return;
  }
  FAIL() << "no lake on any of the planets";
}

// A camera in a lake starts its paths in the water (shaders/world_sea.h.slang): what it is in is the
// planet's to say
TEST(WorldMapWater, APointUnderALakesSurfaceIsInIt) {
  // some planet of a few has a lake
  for(const int seed : {1, 2, 3, 4}) {
    const W::World    held = seed == 1 ? W::World{} : W::make({.seed = seed}, {.map = kCells});
    const W::World&   w    = seed == 1 ? planet() : held;
    const W::BaseMap& m    = *w.base;
    if(m.lakes == 0)
      continue;
    int lakes = 0;
    for(uint32_t c = 0; c < m.grid.count(); c++) {
      if(m.kind[c] != W::eMapLake)
        continue;
      const glm::dvec3 d = m.grid.centre(c);
      const W::Sample  s = W::sample(w, d, 1.0);
      if(!(s.water > s.elevation + 1.0))
        continue;  // the ground's fine relief stands out of it here, or nearly
      lakes++;
      // half way down it: in it, and it says its level; over its surface: in none
      EXPECT_NEAR(W::inlandWaterOver(w, W::toScene(w, d, 0.5 * (s.water + s.elevation))), s.water, 1e-6);
      EXPECT_EQ(W::inlandWaterOver(w, W::toScene(w, d, s.water + 0.2)), W::kDry);
    }
    EXPECT_GT(lakes, 3);
    // dry ground has none over it, nor has the sea, under its surface or over it
    for(uint32_t i = 0; i < 3000; i++) {
      const glm::dvec3 d = spread(i, 3000);
      const W::Sample  s = W::sample(w, d, 1.0);
      if(s.water > -1.0e20)
        continue;  // a river or a lake is near
      EXPECT_EQ(W::inlandWaterOver(w, W::toScene(w, d, s.elevation < 0.0 ? 0.5 * s.elevation : s.elevation + 1.0)), W::kDry);
      EXPECT_EQ(W::inlandWaterOver(w, W::toScene(w, d, std::max(s.elevation, 0.0) + 30.0)), W::kDry);
    }
    // a planet with no map has no inland water
    const W::World bare = W::make({}, {.base = false});
    EXPECT_EQ(W::inlandWaterOver(bare, glm::dvec3(0.0, -5.0, 0.0)), W::kDry);
    return;
  }
  FAIL() << "no lake on any of the planets";
}

// A deep lake's bed can lie under the sea's level. It is the lake's bed all the same: dark mud, not
// the pale sand of the sea's shallows (which drew a disc in the lake, seen from the air)
TEST(WorldMapWater, ALakesBedUnderTheSeasLevelIsStillALakesBed) {
  const W::World&   w     = planet();
  const W::BaseMap& m     = *w.base;
  int               found = 0;
  for(uint32_t c = 0; c < m.grid.count(); c++) {
    if(m.kind[c] != W::eMapLake)
      continue;
    const glm::dvec3 d = m.grid.centre(c);
    const W::Sample  s = W::sample(w, d, 1.0);
    if(!(s.elevation < -0.5) || !(s.water > s.elevation + 8.0))
      continue;
    found++;
    EXPECT_LT(std::max({s.colour.x, s.colour.y, s.colour.z}), 0.1F) << "elevation " << s.elevation << ", water " << s.water;
    // and the camera there is in the lake, under the sea's level or not
    EXPECT_NEAR(W::inlandWaterOver(w, W::toScene(w, d, s.elevation + 0.3)), s.water, 1e-6);
  }
  EXPECT_GT(found, 0) << "this planet's deepest lake goes under the sea's level by its south-east shore";
}

TEST(WorldMapWater, TheFiguresStandOnDryGround) {
  for(const int seed : {1, 2, 3}) {
    const W::World w = W::make({.seed = seed}, {.map = kCells});
    for(double a = 0.0; a < 6.28; a += 0.5)
      for(const double away : {0.0, 10.0, 30.0}) {
        const W::Sample s = W::sample(w, W::toPlanet(w, glm::dvec3(std::cos(a), 0.0, std::sin(a)) * away), 1.0);
        EXPECT_FALSE(s.water > s.elevation) << seed;
        EXPECT_GT(s.shore, 10.0F) << seed;
      }
  }
}

TEST(WorldMapRain, TheLandIsWetInPlacesAndDryInOthers) {
  const W::World& w    = planet();
  int             land = 0, dry = 0, wet = 0;
  for(uint32_t i = 0; i < 6000; i++) {
    const glm::dvec3 d = spread(i, 6000);
    const float      r = W::mapRain(*w.base, d);
    EXPECT_GE(r, 0.0F);
    EXPECT_LE(r, 1.0F);
    if(W::sample(w, d, 100.0).elevation <= 0.0)
      continue;
    land++;
    dry += r < 0.25F;
    wet += r > 0.55F;
  }
  ASSERT_GT(land, 1000);
  EXPECT_GT(dry, land / 20);
  EXPECT_GT(wet, land / 20);
}

// The worn land's broad slope points uphill, lies along the ground, is one slope from either side of
// a cube's edge, and is kept again at half the cells, and half again
TEST(WorldMapSlope, ItPointsUphillAndIsTheSameAcrossTheCubesEdges) {
  const W::World&   w = planet();
  const W::BaseMap& m = *w.base;
  ASSERT_FALSE(m.slopes.empty());
  ASSERT_EQ(m.slopes.front().cells, W::slopeCellsFor(m.grid.cells()));
  EXPECT_EQ(W::slopeCellsFor(1024), 256U);
  EXPECT_EQ(W::slopeCellsFor(64), 64U);
  for(size_t l = 1; l < m.slopes.size(); l++)
    EXPECT_EQ(m.slopes[l].cells * 2, m.slopes[l - 1].cells);
  EXPECT_EQ(W::slopeLevelFor(m, w.spec.radius, 0.5 * kPi * w.spec.radius / double(m.slopes.front().cells)), 0);
  EXPECT_EQ(W::slopeLevelFor(m, w.spec.radius, 2.0 * kPi * w.spec.radius / double(m.slopes.front().cells)), 2);
  EXPECT_EQ(W::slopeLevelFor(m, w.spec.radius, 1.0e9), int(m.slopes.size()) - 1);
  const auto heightAt = [&](const glm::dvec3& d) {
    const W::MapPoint p = m.grid.at(d);
    const int         n = int(m.grid.cells());
    return double(m.height[m.grid.index(p.face, uint32_t(std::clamp(int(std::lround(p.x)), 0, n - 1)),
                                        uint32_t(std::clamp(int(std::lround(p.y)), 0, n - 1)))]);
  };
  const double step  = 3.0 * 0.5 * kPi / double(m.grid.cells());  // three cells, of the radius
  int          steep = 0, uphill = 0;
  for(uint32_t i = 0; i < 4000; i++) {
    const glm::dvec3 d = spread(i, 4000), g = W::mapSlope(m, d);
    EXPECT_NEAR(glm::dot(g, d), 0.0, 1e-9);
    if(glm::length(g) < 0.08)
      continue;
    const glm::dvec3 up = glm::normalize(g);
    steep++;
    uphill += heightAt(glm::normalize(d + up * step)) > heightAt(glm::normalize(d - up * step));
  }
  ASSERT_GT(steep, 200);
  EXPECT_GT(uphill, steep * 9 / 10);

  double most = 0.0;
  for(int level = 0; level < int(m.slopes.size()); level++)
    for(uint8_t face = 0; face < 6; face++)
      for(int side = 0; side < 4; side++)
        for(int k = 0; k <= 200; k++) {
          const double along = -1.0 + 2.0 * double(k) / 200.0;
          const auto   at    = [&](double off) {
            return W::direction(face,
                                side == 0 ? -off :
                                side == 1 ? off :
                                            along,
                                side == 2 ? -off :
                                side == 3 ? off :
                                            along);
          };
          const glm::dvec3 in = W::mapSlope(m, at(1.0 - 1e-9), level), out = W::mapSlope(m, at(1.0 + 1e-9), level);
          most = std::max(most, glm::length(in - out));
        }
  EXPECT_LT(most, 1e-5);
}

// Gullies: running water's furrows down the slopes. None where the land is level, by the sea or on
// its floor; they run down the slope, not across it; and none finer than what draws them.
TEST(WorldMapGullies, TheSlopesAreFurrowedDownTheirFall) {
  // the land up to the gullies, and the same without them
  W::World   with = planet();
  const auto stage =
      std::find_if(with.stages.begin(), with.stages.end(), [](const W::Stage& s) { return s.name == "gullies"; });
  ASSERT_NE(stage, with.stages.end());
  with.stages.erase(stage + 1, with.stages.end());
  W::World bare = with;
  bare.stages.pop_back();
  ASSERT_EQ(bare.stages.back().name, "base");
  const W::BaseMap& m        = *with.base;
  const double      R        = with.spec.radius;
  const double      largest  = R / 40.0;                                // from one of the widest to the next
  const int         broad    = W::slopeLevelFor(m, R, 0.75 * largest);  // the land's slope they follow
  const auto        steepest = [&](const glm::dvec3& d) {
    double most = 0.0;
    for(int l = 0; l <= broad; l++)
      most = std::max(most, glm::length(W::mapSlope(m, d, l)));
    return most;
  };

  int    slopes = 0, sea = 0, level = 0;
  double furrowed = 0.0, across = 0.0, along = 0.0;
  for(uint32_t i = 0; i < 6000; i++) {
    const glm::dvec3 d     = spread(i, 6000);
    const W::Sample  b     = W::sample(bare, d, 2.0);
    const double     cut   = W::sample(with, d, 2.0).elevation - b.elevation;
    const double     steep = steepest(d);
    // no deeper than a share of the widest one's width, and nothing where the land is level
    EXPECT_LE(std::abs(cut), 0.35 * largest);
    if(steep < 0.03) {
      level++;
      EXPECT_EQ(cut, 0.0);
    }
    if(b.elevation <= 1.0) {
      sea++;
      EXPECT_EQ(cut, 0.0);
    }
    // what draws a gully with fewer than four points across it draws none
    EXPECT_EQ(W::sample(with, d, 0.26 * largest).elevation, W::sample(bare, d, 0.26 * largest).elevation);
    const glm::dvec3 rise = W::mapSlope(m, d, broad);
    if(glm::length(rise) < 0.15 || b.elevation < 60.0 || b.shore < 400.0F)
      continue;
    slopes++;
    furrowed += std::abs(cut);
    // the widest alone (what draws them finer has finer ones, turned into these): a step along the
    // rise stays in its furrow, a step across it leaves it
    const double     footprint = largest / 8.0, pace = 0.1 * largest / R;
    const glm::dvec3 up = glm::normalize(rise), side = glm::cross(d, up);
    const auto       cutAt = [&](const glm::dvec3& at) {
      return W::sample(with, at, footprint).elevation - W::sample(bare, at, footprint).elevation;
    };
    const double here = cutAt(d);
    along += std::abs(cutAt(glm::normalize(d + up * pace)) - here);
    across += std::abs(cutAt(glm::normalize(d + side * pace)) - here);
  }
  ASSERT_GT(slopes, 50);
  ASSERT_GT(sea, 1000);
  ASSERT_GT(level, 100);
  EXPECT_GT(furrowed / double(slopes), 1.0);  // metres, on a planet 20 km in radius
  EXPECT_GT(across, 2.0 * along);

  // a planet with no map has none
  const W::World dry = W::make({}, {.base = false});
  EXPECT_TRUE(std::none_of(dry.stages.begin(), dry.stages.end(), [](const W::Stage& s) { return s.name == "gullies"; }));
}

// Not a test: what a quad's ground costs to make, with the gullies and without
