// Which of a planet's quads draw as the eye moves (world/stream.hpp): the first cut whole before any of it
// shows, and at every step after a whole cut, the sphere once over; and how long a planet and its first
// cut take to make, which the log of a run says too.

#include "engine/world/stream.hpp"

#include "engine/world/base_map.hpp"
#include "engine/world/parallel.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>

namespace {

namespace W = fv::world;
using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point from) {
  return std::chrono::duration<double, std::milli>(Clock::now() - from).count();
}

// `count` directions spread over the sphere
glm::dvec3 spread(uint32_t i, uint32_t count) {
  const double y   = 1.0 - 2.0 * (double(i) + 0.5) / double(count);
  const double r   = std::sqrt(std::max(1.0 - y * y, 0.0));
  const double phi = double(i) * 2.399963229728653;
  return {r * std::cos(phi), y, r * std::sin(phi)};
}

std::shared_ptr<const W::World> small() {
  static const auto w = std::make_shared<const W::World>(W::make({.seed = 3, .radius = 5000.0}, {.map = 128}));
  return w;
}

// Every direction in exactly one shown quad
void expectWhole(const W::Stream& s) {
  ASSERT_FALSE(s.shown().empty());
  constexpr uint32_t kSamples = 2000;
  for(uint32_t i = 0; i < kSamples; i++) {
    const glm::dvec3 d  = spread(i, kSamples);
    int              in = 0;
    for(const auto& [q, chunk] : s.shown())
      in += W::contains(q, d) ? 1 : 0;
    ASSERT_EQ(in, 1) << "direction " << i;
  }
}

// Makes what is wanted until nothing is, the cut whole at every step it changes
size_t settle(W::Stream& s) {
  size_t made = 0;
  for(std::vector<W::Quad> ask = s.wanted(); !ask.empty(); ask = s.wanted()) {
    std::vector<W::Chunk> chunks(ask.size());
    W::parallelFor(ask.size(), 1, [&](size_t begin, size_t end) {
      for(size_t i = begin; i < end; i++)
        chunks[i] = W::makeChunk(s.world(), ask[i]);
    });
    made += ask.size();
    if(s.land(std::move(chunks)))
      expectWhole(s);
  }
  return made;
}

}  // namespace

TEST(WorldStream, TheFirstCutShowsWholeAndCoversTheSphereOnce) {
  W::Stream s(small());
  EXPECT_TRUE(s.wanted().empty()) << "nothing before an eye";
  ASSERT_TRUE(s.follow(glm::dvec3(0.0, 1.7, 0.0), 0.0));
  const std::vector<W::Quad> first = s.wanted();
  EXPECT_EQ(first.size(), s.selection().leaves.size()) << "the first cut is asked for whole";
  // half of it made: nothing shows
  std::vector<W::Chunk> half;
  for(size_t i = 0; i < first.size() / 2; i++)
    half.push_back(W::makeChunk(s.world(), first[i]));
  EXPECT_FALSE(s.land(std::move(half)));
  EXPECT_TRUE(s.shown().empty());
  std::vector<W::Chunk> rest;
  for(size_t i = first.size() / 2; i < first.size(); i++)
    rest.push_back(W::makeChunk(s.world(), first[i]));
  EXPECT_TRUE(s.land(std::move(rest)));
  expectWhole(s);
  EXPECT_EQ(s.waiting(), 0u);
  EXPECT_TRUE(s.wanted().empty());
}

TEST(WorldStream, AsTheEyeMovesTheCutStaysWholeAndFollowsIt) {
  W::Stream s(small());
  s.follow(glm::dvec3(0.0, 1.7, 0.0), 0.0);
  settle(s);
  const size_t near = s.shown().size();
  // up to orbit: coarser, fewer quads, whole at every step
  const glm::dvec3 high = W::toScene(s.world(), W::toPlanet(s.world(), glm::dvec3(0.0)), 3.0 * s.world().spec.radius);
  ASSERT_TRUE(s.follow(high, 10.0));
  EXPECT_GT(settle(s), 0u);
  EXPECT_LT(s.shown().size(), near);
  EXPECT_EQ(s.waiting(), 0u);
  // and down on the far side
  const glm::dvec3 far = W::toScene(s.world(), -W::toPlanet(s.world(), glm::dvec3(0.0)), 2.0);
  ASSERT_TRUE(s.follow(far, 20.0));
  settle(s);
  EXPECT_EQ(s.waiting(), 0u);
  for(const W::Quad& q : s.selection().leaves)
    EXPECT_TRUE(s.shown().contains(q));
  // an eye that hardly moves selects nothing again
  EXPECT_FALSE(s.follow(far + glm::dvec3(0.01, 0.0, 0.0), 20.1));
}

namespace {
// The finest quads a selection draws
uint8_t finest(const W::Selection& selection) {
  uint8_t level = 0;
  for(const W::Quad& q : selection.leaves)
    level = std::max(level, q.level);
  return level;
}
}  // namespace

// An eye that flies low and fast is cut coarser (no quad narrower than it passes in a moment); once it
// stops, followed where it stands its speed dies down as it did a frame at a time, and the cut comes back
// to it as fine as an eye that stood there all along
TEST(WorldStream, AnEyeThatStopsHasItsSpeedDieDownAndTheCutComesBackToIt) {
  W::Stream  s(small());
  glm::dvec3 eye(0.0, 40.0, 0.0);
  double     t = 0.0;
  for(int i = 0; i < 30; ++i) {
    eye.x += 10.0;  // 600 m/s, 10 m a frame: a flight, not a jump
    t += 1.0 / 60.0;
    s.follow(eye, t);
  }
  ASSERT_TRUE(s.moving());
  W::Stream still(small());
  still.follow(eye, 0.0);
  EXPECT_LT(finest(s.selection()), finest(still.selection())) << "coarser at speed";
  bool again = false;
  for(int i = 0; i < 40 && s.moving(); ++i) {
    t += 0.1;
    again = s.follow(eye, t) || again;
  }
  EXPECT_FALSE(s.moving()) << "stopped within four seconds";
  EXPECT_TRUE(again) << "selected again as it slowed";
  EXPECT_EQ(finest(s.selection()), finest(still.selection()));
}

TEST(WorldStream, AChunkIsItsGroundAndItsWaterAsTheRendererDrawsThem) {
  const W::World& w = *small();
  W::Stream       s(small());
  s.follow(glm::dvec3(0.0, 1.7, 0.0), 0.0);
  settle(s);
  bool anyWater = false;
  for(const auto& [q, c] : s.shown()) {
    ASSERT_TRUE(c.ground.vertices);
    const fv::scene::Vertices& v = *c.ground.vertices;
    EXPECT_EQ(v.normals.size(), v.positions.size());
    EXPECT_EQ(v.colors.size(), v.positions.size());
    EXPECT_EQ(c.ground.indices.size() % 3, 0u);
    EXPECT_GT(c.bytes(), 0u);
    anyWater = anyWater || c.water.vertices != nullptr;
  }
  (void)w;
  EXPECT_TRUE(anyWater) << "a planet with rivers and lakes has water meshes somewhere in its cut";
}

// How long a planet takes to make, and its first cut, at the old app's default size and the sample's (a
// 100 km planet from its file's numbers): the numbers a run's log gives too. Under a CPU cap they read high.
TEST(WorldStream, APlanetAndItsFirstCutAreMadeInSeconds) {
  for(const double radius : {20000.0, 100000.0}) {
    const auto   started = Clock::now();
    const auto   world   = std::make_shared<const W::World>(W::make({.seed = 11, .radius = radius, .sea = 0.65}));
    const double madeMs  = msSince(started);
    W::Stream    s(world);
    const auto   cutFrom = Clock::now();
    s.follow(glm::dvec3(0.0, 1.7, 4.0), 0.0);
    const std::vector<W::Quad> ask = s.wanted();
    std::vector<W::Chunk>      chunks(ask.size());
    W::parallelFor(ask.size(), 1, [&](size_t begin, size_t end) {
      for(size_t i = begin; i < end; i++)
        chunks[i] = W::makeChunk(*world, ask[i]);
    });
    uint64_t bytes     = 0;
    uint64_t triangles = 0;
    for(const W::Chunk& c : chunks) {
      bytes += c.bytes();
      triangles += (c.ground.indices.size() + c.water.indices.size()) / 3;
    }
    ASSERT_TRUE(s.land(std::move(chunks)));
    const double cutMs = msSince(cutFrom);
    std::printf(
        "[ planet   ] %.0f km: made in %.0f ms (%u map cells a face, %u lakes, %zu river pieces); first cut of %zu quads, "
        "%llu triangles, %.1f MB of meshes, in %.0f ms\n",
        radius / 1000.0, madeMs, world->base ? world->base->grid.cells() : 0u, world->base ? world->base->lakes : 0u,
        world->base ? world->base->pieces.size() : size_t(0), ask.size(), static_cast<unsigned long long>(triangles),
        double(bytes) / 1e6, cutMs);
    EXPECT_LT(madeMs, 120000.0);
  }
}
