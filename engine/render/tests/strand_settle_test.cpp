#include "engine/render/strand_settle.hpp"

#include "engine/scene/strands.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <numeric>
#include <vector>

namespace shaderio = fv::render::shaderio;
using fv::render::SettleTables;
using fv::render::settleTables;
using fv::scene::RenderScene;
using fv::scene::Strands;

namespace {

// The renderer's small step, as the settle pass takes them
constexpr float kStep = shaderio::kSettleStep;

// One strand through `points`, settling by `dynamics`, drawn in two pieces a segment; with `grown`, a
// hair grown about it too, shifted across and out
std::shared_ptr<Strands> strandOf(const std::vector<glm::vec3>& points, const Strands::Dynamics& dynamics, bool grown = false) {
  auto       strands = std::make_shared<Strands>();
  const auto n       = uint32_t(points.size());
  strands->start     = {0, n};
  for(uint32_t c = 0; c < n; ++c) {
    strands->points.push_back(c);
    strands->along.push_back(float(c) / float(n - 1));
    strands->halfWidth.push_back(0.001f * float(c + 1));
  }
  strands->dynamics   = {dynamics};
  strands->dynamicsOf = {0};
  if(grown) {
    strands->shift.assign(n, glm::vec2(0.0f));
    for(uint32_t c = 0; c < n; ++c) {
      strands->points.push_back(c);
      strands->along.push_back(strands->along[c]);
      strands->halfWidth.push_back(strands->halfWidth[c]);
      strands->shift.push_back(glm::vec2(0.002f, 0.001f * float(c)));
    }
    strands->start.push_back(2 * n);
    strands->dynamicsOf.push_back(0);
  }
  return strands;
}

RenderScene sceneOf(std::shared_ptr<Strands> strands, const std::vector<glm::vec3>& cage) {
  RenderScene scene;
  scene.vertices = {fv::scene::expandStrands(*strands, cage)};
  scene.settling = {{.vertices = 0, .strands = std::move(strands), .cage = cage}};
  return scene;
}

// A collider for none
shaderio::SettleHit nothing(glm::vec3, glm::vec3 to, float) {
  return {.position = to, .normal = glm::vec3(0.0f), .hit = 0};
}

// A ball of `radius` about the origin, met from outside on the way from `from` to `to`, as the
// shader's rays meet a surface: `to` kept `offset` off it
struct Ball {
  float radius = 0.1f;

  shaderio::SettleHit operator()(glm::vec3 from, glm::vec3 to, float offset) const {
    shaderio::SettleHit out{.position = to, .normal = glm::vec3(0.0f), .hit = 0};
    const glm::vec3     d = to - from;
    const float         l = glm::length(d);
    if(!(l > 0.0f) || glm::length(from) < radius)
      return out;
    const glm::vec3 dir = d / l;
    const float     b   = glm::dot(from, dir);
    const float     c   = glm::dot(from, from) - radius * radius;
    const float     h   = b * b - c;
    if(h < 0.0f)
      return out;
    const float t = -b - std::sqrt(h);
    if(t < 0.0f || t > l + offset)
      return out;
    const glm::vec3 hit   = from + dir * t;
    const glm::vec3 n     = glm::normalize(hit);
    const float     depth = glm::dot(to - hit, n) - offset;
    if(depth >= 0.0f)
      return out;
    return {.position = to - n * depth, .normal = n, .hit = 1};
  }
};

// Settles the tables' chains for `seconds`, as the pass steps them; their points as they stand
template <class Collide>
std::vector<glm::vec3> settled(const SettleTables& tables, float seconds, Collide collide, float ground = shaderio::kNoGround) {
  std::vector<glm::vec4> position = tables.position, previous = tables.position;
  for(int s = 0; s < int(seconds / kStep); ++s)
    for(const shaderio::GpuSettleChain& chain : tables.chains)
      shaderio::settleChain(chain, tables.dynamics[chain.dynamics], position.data(), previous.data(),
                            tables.rest.data(), kStep, ground, collide);
  std::vector<glm::vec3> out;
  for(const glm::vec4& p : position)
    out.emplace_back(p);
  return out;
}

// A level strand of `length` metres in `count` points, from `root` along +X
std::vector<glm::vec3> level(glm::vec3 root, float length, uint32_t count) {
  std::vector<glm::vec3> points;
  for(uint32_t c = 0; c < count; ++c)
    points.push_back(root + glm::vec3(length * float(c) / float(count - 1), 0.0f, 0.0f));
  return points;
}

// A strand hanging from `root`, `length` long, waving across X 1.5 cm either way every 10 cm (a long
// wavy hair's guide's waves)
std::vector<glm::vec3> hanging(glm::vec3 root, float length, uint32_t count) {
  std::vector<glm::vec3> points;
  for(uint32_t c = 0; c < count; ++c) {
    const float y = length * float(c) / float(count - 1);
    points.push_back(root + glm::vec3(0.015f * std::sin(y / 0.1f * 6.2831853f), -y, 0.0f));
  }
  return points;
}

void expectLengthsKept(const std::vector<glm::vec3>& before, const std::vector<glm::vec3>& after, float share) {
  for(size_t c = 0; c + 1 < before.size(); ++c) {
    const float was = glm::distance(before[c], before[c + 1]);
    EXPECT_NEAR(glm::distance(after[c], after[c + 1]), was, was * share) << "segment " << c;
  }
}

}  // namespace

TEST(StrandSettle, ItsRibbonsAreDrawnAsTheCpuDrawsThem) {
  // a curling strand and a hair grown about it, its segments in two pieces
  std::vector<glm::vec3> cage;
  for(int c = 0; c < 7; ++c)
    cage.emplace_back(0.03f * std::cos(float(c)), 1.6f - 0.02f * float(c), 0.03f * std::sin(float(c)));
  const RenderScene  scene  = sceneOf(strandOf(cage, {}, true), cage);
  const SettleTables tables = settleTables(scene, std::vector<size_t>{0}, std::vector<size_t>{0});
  ASSERT_EQ(tables.strands.size(), 2u);
  ASSERT_EQ(tables.chains.size(), 1u);  // the grown hair moves with its guide
  ASSERT_EQ(tables.drawnVertices, scene.vertices[0].positions.size());
  std::vector<float> positions(tables.drawnVertices * 3), normals(tables.drawnVertices * 3);
  for(const shaderio::GpuRibbonStrand& strand : tables.strands)
    shaderio::expandRibbon(strand, tables.sets[strand.set], tables.cage.data(), tables.pointCage.data(),
                           tables.halfWidth.data(), tables.shift.data(), positions.data(), normals.data(), 1.0f);
  for(size_t v = 0; v < tables.drawnVertices; ++v)
    for(int k = 0; k < 3; ++k) {
      EXPECT_NEAR(positions[v * 3 + k], scene.vertices[0].positions[v][k], 1e-6f) << "vertex " << v;
      EXPECT_NEAR(normals[v * 3 + k], scene.vertices[0].normals[v][k], 1e-5f) << "vertex " << v;
    }
  // the strand above runs straight out nowhere; where one does, both take the same across
  EXPECT_EQ(shaderio::kRibbonLeastAcross, fv::scene::kRibbonLeastAcross);
  EXPECT_EQ(shaderio::kRibbonNotUpright, fv::scene::kRibbonNotUpright);
}

TEST(StrandSettle, ALevelStrandBendsDownUnderItsWeightItsRootAndLengthsKept) {
  const std::vector<glm::vec3> drawn  = level(glm::vec3(0.0f, 1.6f, 0.0f), 0.3f, 16);
  const RenderScene            scene  = sceneOf(strandOf(drawn, {}), drawn);
  const SettleTables           tables = settleTables(scene, std::vector<size_t>{0}, std::vector<size_t>{0});
  const std::vector<glm::vec3> after  = settled(tables, 4.0f, nothing);
  EXPECT_EQ(after.front(), drawn.front());
  expectLengthsKept(drawn, after, 0.01f);
  EXPECT_LT(after.back().y, 1.6f - 0.15f);  // its tip more than half its length down
}

TEST(StrandSettle, AHangingStrandKeepsItsWaves) {
  // waves a centimetre either way: they open a little under the strand's weight, and stay
  const std::vector<glm::vec3> drawn  = hanging(glm::vec3(0.0f, 1.6f, 0.0f), 0.3f, 61);
  const RenderScene            scene  = sceneOf(strandOf(drawn, {}), drawn);
  const SettleTables           tables = settleTables(scene, std::vector<size_t>{0}, std::vector<size_t>{0});
  const std::vector<glm::vec3> after  = settled(tables, 4.0f, nothing);
  float                        widest = 0.0f;
  for(const glm::vec3& p : after)
    widest = std::max(widest, std::abs(p.x));
  EXPECT_GT(widest, 0.007f);
  EXPECT_GT(after.back().y, drawn.back().y - 0.03f);   // its tip dropped by under a tenth of its length
  EXPECT_NEAR(after.back().x, drawn.back().x, 0.01f);  // and still under its root
  expectLengthsKept(drawn, after, 0.01f);
}

TEST(StrandSettle, AStrandRestsOnWhatItFallsOntoItsOffsetOff) {
  // from the top of a ball (a head) out level: it falls over the ball's side and hangs
  const Ball                   ball;
  const std::vector<glm::vec3> drawn = level(glm::vec3(0.0f, ball.radius + 0.002f, 0.0f), 0.3f, 16);
  Strands::Dynamics            soft;
  soft.shapeRoot = soft.shapeTip      = 0.3f;
  const RenderScene            scene  = sceneOf(strandOf(drawn, soft), drawn);
  const SettleTables           tables = settleTables(scene, std::vector<size_t>{0}, std::vector<size_t>{0});
  const std::vector<glm::vec3> after  = settled(tables, 4.0f, ball);
  // outside it: up to its offset off it, less where it lies along its curve between two rays
  for(size_t c = 0; c < after.size(); ++c)
    EXPECT_GE(glm::length(after[c]), ball.radius) << "point " << c;
  EXPECT_LT(after.back().y, 0.0f);  // over the side, hanging
  // and above the ground it would fall to
  const std::vector<glm::vec3> grounded = settled(tables, 4.0f, nothing, -0.05f);
  for(size_t c = 0; c < grounded.size(); ++c)
    EXPECT_GE(grounded[c].y, -0.05f + soft.offset - 1e-5f) << "point " << c;
}

TEST(StrandSettle, AStrandStaysWhereItIsWithoutDynamicsAndItsShapeTurnsAsItsParent) {
  // a strand of no dynamics isn't a chain
  std::vector<glm::vec3> drawn = level(glm::vec3(0.0f), 0.1f, 4);
  auto                   still = strandOf(drawn, {});
  still->dynamicsOf            = {Strands::kStill};
  EXPECT_TRUE(settleTables(sceneOf(still, drawn), std::vector<size_t>{0}, std::vector<size_t>{0}).chains.empty());
  // the turns compose: a quarter turn about Z, then about X, is the one that takes +X to +Z
  const glm::vec4 aboutZ = shaderio::settleTurn(glm::vec3(1, 0, 0), glm::vec3(0, 1, 0));
  const glm::vec4 aboutX = shaderio::settleTurn(glm::vec3(0, 1, 0), glm::vec3(0, 0, 1));
  const glm::vec3 turned = shaderio::settleRotate(shaderio::settleAfter(aboutX, aboutZ), glm::vec3(1, 0, 0));
  EXPECT_NEAR(glm::distance(turned, glm::vec3(0, 0, 1)), 0.0f, 1e-6f);
  EXPECT_NEAR(glm::distance(shaderio::settleRotate(shaderio::settleTurn(glm::vec3(0, 1, 0), glm::vec3(0, -1, 0)), glm::vec3(0, 1, 0)),
                            glm::vec3(0, -1, 0)),
              0.0f, 1e-6f);
}


TEST(StrandSettle, ALongFineStrandStaysWholeLevelOrHanging) {
  // 80 points over 60 cm, as a long dForce hair's guides have them
  for(const bool levelOut : {true, false}) {
    const std::vector<glm::vec3> drawn =
        levelOut ? level(glm::vec3(0.0f, 1.6f, 0.0f), 0.6f, 80) : hanging(glm::vec3(0.0f, 1.6f, 0.0f), 0.6f, 80);
    const RenderScene            scene  = sceneOf(strandOf(drawn, {}), drawn);
    const SettleTables           tables = settleTables(scene, std::vector<size_t>{0}, std::vector<size_t>{0});
    const std::vector<glm::vec3> after  = settled(tables, 4.0f, nothing);
    expectLengthsKept(drawn, after, 0.02f);
    float reach = 0.0f;  // along it
    for(size_t c = 0; c + 1 < drawn.size(); ++c)
      reach += glm::distance(drawn[c], drawn[c + 1]);
    for(const glm::vec3& p : after)
      ASSERT_LT(glm::distance(p, drawn.front()), reach * 1.01f) << (levelOut ? "level" : "hanging");  // nothing flew off
    if(levelOut)
      EXPECT_LT(after.back().y, 1.6f - 0.3f);  // its tip more than half its length down
    else
      EXPECT_GT(after.back().y, drawn.back().y - 0.06f);  // its waves kept
  }
}

namespace {

// `count` strands of `points` points side by side over `cage` (appended to it), each a guide that
// settles, their segments in two pieces; their parts' triangles appended as the DAZ import appends them
std::shared_ptr<Strands> hairOf(uint32_t count, uint32_t points, std::vector<glm::vec3>& cage) {
  auto strands   = std::make_shared<Strands>();
  strands->start = {0};
  for(uint32_t i = 0; i < count; ++i) {
    for(uint32_t c = 0; c < points; ++c) {
      strands->points.push_back(uint32_t(cage.size()));
      strands->along.push_back(float(c) / float(points - 1));
      strands->halfWidth.push_back(0.001f);
      cage.emplace_back(0.01f * float(i), 1.6f - 0.02f * float(c), 0.0f);
    }
    strands->start.push_back(uint32_t(strands->points.size()));
  }
  strands->dynamics = {Strands::Dynamics{}};
  strands->dynamicsOf.assign(count, 0);
  strands->lodOrdered = true;
  return strands;
}

// The triangles of `strands`' strands `of`, a part's as the DAZ import appends a group's: in the order of
// their level of detail
std::vector<uint32_t> groupOf(const Strands& strands, std::vector<size_t> of) {
  fv::scene::sortByLod(of);
  std::vector<uint32_t> out;
  for(const size_t i : of)
    strands.appendTriangles(i, out);
  return out;
}

// Strands `first` up to `end`
std::vector<size_t> strandsFrom(size_t first, size_t end) {
  std::vector<size_t> out(end - first);
  std::iota(out.begin(), out.end(), first);
  return out;
}
}  // namespace

TEST(StrandSettle, ItsLiveHairIsAShareOfItsStrandsAtTheHeadOfItsTriangles) {
  // 200 strands of three points side by side, each a guide, their segments in two pieces
  constexpr uint32_t     kStrands = 200;
  std::vector<glm::vec3> cage;
  const auto             strands = hairOf(kStrands, 3, cage);
  // a part's triangles as the DAZ import appends them: its strands in the order of their level of detail
  const std::vector<uint32_t> sorted           = groupOf(*strands, strandsFrom(0, kStrands));
  constexpr uint32_t          kStrandTriangles = 2 * 2 * 2;  // two segments, two pieces each, two triangles a piece

  // a quarter of it: the strands below a quarter, whose triangles lead
  uint32_t below = 0;
  for(size_t i = 0; i < kStrands; ++i)
    below += fv::scene::lodPlace(i) < 0.25f ? 1 : 0;
  ASSERT_GT(below, 0u);
  ASSERT_LT(below, kStrands);
  std::vector<uint32_t> walked;
  EXPECT_EQ(fv::render::liveTriangles(*strands, sorted, 0.25f, &walked), below * kStrandTriangles);
  ASSERT_EQ(walked.size(), size_t(below));
  for(const uint32_t strand : walked)
    EXPECT_LT(fv::scene::lodPlace(strand), 0.25f) << "strand " << strand;
  // all of it is every triangle; none of it is still the first strand's, so a group too small to have a
  // strand below the share is drawn as it moves all the same
  EXPECT_EQ(fv::render::liveTriangles(*strands, sorted, 1.0f), kStrands * kStrandTriangles);
  EXPECT_EQ(fv::render::liveTriangles(*strands, sorted, 0.0f), kStrandTriangles);
  // triangles in the strands' own order, from strand 4: the first, then those below a half that follow
  // it up to the first past it (strands 4, 5 and 6, not 8 and the rest below a half after 7)
  ASSERT_GE(fv::scene::lodPlace(7), 0.5f);
  ASSERT_LT(fv::scene::lodPlace(8), 0.5f);
  std::vector<uint32_t> unsorted;
  for(const size_t i : strandsFrom(4, kStrands))
    strands->appendTriangles(i, unsorted);
  walked.clear();
  EXPECT_EQ(fv::render::liveTriangles(*strands, unsorted, 0.5f, &walked), 3 * kStrandTriangles);
  EXPECT_EQ(walked, (std::vector<uint32_t>{4, 5, 6}));
  // triangles that aren't a strand's whole are none of it
  EXPECT_EQ(fv::render::liveTriangles(*strands, std::vector<uint32_t>{1, 2, 3}, 1.0f), 0u);

  // a hair this small is drawn whole while it moves: every strand is live
  EXPECT_EQ(fv::render::liveShare(*strands), 1.0f);
  RenderScene scene         = sceneOf(strands, cage);
  scene.parts               = {{.vertices = 0, .indices = sorted}};
  const SettleTables tables = settleTables(scene, std::vector<size_t>{0}, std::vector<size_t>{0});
  ASSERT_EQ(tables.setLive.size(), 1u);
  EXPECT_EQ(tables.setLive[0].count, kStrands);
  EXPECT_EQ(tables.live.size(), size_t(kStrands));
  EXPECT_EQ(tables.partLive, std::vector<uint32_t>{kStrands * kStrandTriangles});
  // a hair whose triangles weren't appended in that order (not the DAZ import's, Strands::lodOrdered) has
  // none: it settles out of sight, though its triangles lead with whole strands
  auto unordered          = std::make_shared<Strands>(*strands);
  unordered->lodOrdered   = false;
  RenderScene other       = sceneOf(unordered, cage);
  other.parts             = scene.parts;
  const SettleTables none = settleTables(other, std::vector<size_t>{0}, std::vector<size_t>{0});
  ASSERT_EQ(none.setLive.size(), 1u);
  EXPECT_EQ(none.setLive[0].count, 0u);
  EXPECT_TRUE(none.live.empty());
  EXPECT_EQ(none.partLive, std::vector<uint32_t>{0});
  // one of more triangles than a frame draws is a share of them, as many as it draws
  Strands large;
  large.points.assign(4 * fv::render::kLiveTriangles, 0);
  large.start       = {0, uint32_t(large.points.size())};
  const float share = fv::render::liveShare(large);
  EXPECT_NEAR(share * float(large.segmentCount() * 2 * large.pieces), float(fv::render::kLiveTriangles), 4.0f);

  // drawn wider, a ribbon's edges stand that much further apart about the same middle
  std::vector<float> narrow(tables.drawnVertices * 3), wide(tables.drawnVertices * 3), normals(tables.drawnVertices * 3);
  const shaderio::GpuRibbonStrand& strand = tables.strands[0];
  shaderio::expandRibbon(strand, tables.sets[strand.set], tables.cage.data(), tables.pointCage.data(),
                         tables.halfWidth.data(), tables.shift.data(), narrow.data(), normals.data(), 1.0f);
  shaderio::expandRibbon(strand, tables.sets[strand.set], tables.cage.data(), tables.pointCage.data(),
                         tables.halfWidth.data(), tables.shift.data(), wide.data(), normals.data(), 8.0f);
  const auto vertex = [](const std::vector<float>& from, size_t v) {
    return glm::vec3(from[v * 3], from[v * 3 + 1], from[v * 3 + 2]);
  };
  EXPECT_NEAR(glm::distance(vertex(wide, 0), vertex(wide, 1)), 8.0f * glm::distance(vertex(narrow, 0), vertex(narrow, 1)), 1e-6f);
  EXPECT_NEAR(glm::distance((vertex(wide, 0) + vertex(wide, 1)) * 0.5f, (vertex(narrow, 0) + vertex(narrow, 1)) * 0.5f), 0.0f, 1e-6f);
}

TEST(StrandSettle, EachSetsLiveStrandsAreThoseItsPartsTrianglesLeadWith) {
  // two settling sets, as 7TEST's two hairs, the second's strands after the first's. The first is of more
  // triangles than a frame draws while it moves (20,000 strands of eleven points: 800,000), so a share of
  // them is live; a group of it is three strands past that share. The second's 200 strands are all live.
  constexpr uint32_t     kBig = 20'000, kSmall = 200;
  constexpr uint32_t     kBigTriangles = 10 * 2 * 2;  // ten segments, two pieces each, two triangles a piece
  std::vector<glm::vec3> bigCage, smallCage;
  const auto             big = hairOf(kBig, 11, bigCage), small = hairOf(kSmall, 3, smallCage);
  const float            share = fv::render::liveShare(*big);
  ASSERT_FLOAT_EQ(share, 0.75f);
  std::vector<size_t> few, rest;  // the first three strands past the share, and the rest
  for(size_t i = 0; i < kBig; ++i)
    (few.size() < 3 && fv::scene::lodPlace(i) >= share ? few : rest).push_back(i);
  RenderScene scene;
  scene.settling = {{.vertices = 0, .strands = big, .cage = bigCage}, {.vertices = 1, .strands = small, .cage = smallCage}};
  scene.parts = {{.vertices = 0, .indices = groupOf(*big, rest)},
                 {.vertices = 0, .indices = groupOf(*big, few)},
                 {.vertices = 1, .indices = groupOf(*small, strandsFrom(0, kSmall))},
                 {.vertices = 2, .indices = {0, 1, 2}}};  // of no settling set
  const std::vector<size_t> none(3, 0);
  const SettleTables        tables = settleTables(scene, none, none);
  ASSERT_EQ(tables.setLive.size(), 2u);
  EXPECT_FLOAT_EQ(tables.setLive[0].share, share);
  EXPECT_EQ(tables.setLive[1].share, 1.0f);

  // each part's live triangles are what liveTriangles counts at its head, and each set's live strands
  // (what the ribbons draw) those triangles' strands, among the set's own
  std::array<std::vector<uint32_t>, 2> walked;
  for(size_t p = 0; p < 3; ++p) {
    const uint32_t s = scene.parts[p].vertices;
    EXPECT_EQ(tables.partLive[p], fv::render::liveTriangles(*scene.settling[s].strands, scene.parts[p].indices.items(),
                                                            tables.setLive[s].share, &walked[s]))
        << "part " << p;
  }
  EXPECT_EQ(tables.partLive[3], 0u);
  const std::array<uint32_t, 2> strandBase = {0, kBig};
  for(uint32_t s = 0; s < 2; ++s) {
    std::ranges::sort(walked[s]);
    std::vector<uint32_t> expected;
    for(const uint32_t i : walked[s])
      expected.push_back(strandBase[s] + i);
    const SettleTables::Live& live = tables.setLive[s];
    ASSERT_LE(live.first + live.count, tables.live.size());
    EXPECT_EQ(std::vector<uint32_t>(tables.live.begin() + live.first, tables.live.begin() + live.first + live.count), expected)
        << "set " << s;
    for(const uint32_t at : expected)
      ASSERT_EQ(tables.strands[at].set, s);
  }
  // the first set's: those below its share, and the few's first (the lowest of them) whatever its place
  const auto belowShare = size_t(std::ranges::count_if(rest, [&](size_t i) { return fv::scene::lodPlace(i) < share; }));
  EXPECT_EQ(walked[0].size(), belowShare + 1);
  EXPECT_EQ(tables.partLive[1], kBigTriangles);
  std::vector<size_t> fewSorted = few;
  fv::scene::sortByLod(fewSorted);
  EXPECT_TRUE(std::ranges::binary_search(walked[0], uint32_t(fewSorted[0])));
  EXPECT_NEAR(double(tables.partLive[0] + tables.partLive[1]), double(fv::render::kLiveTriangles),
              0.02 * double(fv::render::kLiveTriangles));
  // the second's: every strand
  EXPECT_EQ(tables.setLive[1].count, kSmall);
}

TEST(StrandSettle, ALiveSettleTakesTheStepsOfTheTimeItsFramesTake) {
  const auto step = double(shaderio::kSettleStep);
  // at any frame rate a second of frames takes a second's steps, to a step: what is short of a step a
  // frame is carried to the next, not dropped
  for(const double rate : {60.0, 75.0, 100.0, 144.0, 165.0}) {
    fv::render::SettlePace pace;
    pace.frame(true, true, true);
    ASSERT_TRUE(pace.live());
    uint32_t steps = 0;
    for(int f = 0; f < int(rate); ++f)
      steps += pace.steps(1.0 / rate, 10.0);
    EXPECT_NEAR(double(steps), 1.0 / step, 1.0) << rate << " frames a second";
  }
  // a frame slower than kLiveStepsAFrame's takes no more, the time past them dropped rather than made up
  fv::render::SettlePace pace;
  pace.frame(true, true, true);
  EXPECT_EQ(pace.steps(0.5, 10.0), fv::render::kLiveStepsAFrame);
  EXPECT_EQ(pace.steps(step, 10.0), 1u);
  // one quicker than a step takes one all the same, and none takes more than are left
  EXPECT_EQ(pace.steps(step / 4.0, 10.0), 1u);
  EXPECT_EQ(pace.steps(0.5, 1.5 * step), 2u);
  // frames of three and a half steps take three, then four (the half carried); a settle anew owes nothing
  pace.frame(true, true, true);
  EXPECT_EQ(pace.steps(3.5 * step, 10.0), 3u);
  EXPECT_EQ(pace.steps(3.5 * step, 10.0), 4u);
  EXPECT_EQ(pace.steps(3.5 * step, 10.0), 3u);
  pace.frame(true, true, true);
  EXPECT_EQ(pace.steps(3.5 * step, 10.0), 3u);
  // out of sight, a frame takes kSettleStepsAFrame whatever its time, and no more than are left
  pace.frame(true, false, true);
  EXPECT_FALSE(pace.live());
  EXPECT_EQ(pace.steps(1.0 / 60.0, 10.0), fv::render::kSettleStepsAFrame);
  EXPECT_EQ(pace.steps(1.0 / 60.0, 2.5 * step), 3u);
}

TEST(StrandSettle, ASettleIsDrawnMovingOrNotAsItStartsToItsEnd) {
  fv::render::SettlePace pace;
  // asked for and watched as it starts: drawn as it moves to its end, though the switch goes off meanwhile
  pace.frame(true, true, true);
  EXPECT_TRUE(pace.live());
  pace.frame(false, false, true);
  EXPECT_TRUE(pace.live());
  // the next takes the switch as it is then and keeps it: turned on meanwhile, it stays out of sight
  pace.frame(true, false, true);
  EXPECT_FALSE(pace.live());
  pace.frame(false, true, true);
  EXPECT_FALSE(pace.live());
  // nobody watching as it starts (Render Image, a still sequence): out of sight
  pace.frame(true, true, false);
  EXPECT_FALSE(pace.live());
  // nor once nobody watches, to its end
  pace.frame(true, true, true);
  ASSERT_TRUE(pace.live());
  pace.frame(false, true, false);
  EXPECT_FALSE(pace.live());
  pace.frame(false, true, true);
  EXPECT_FALSE(pace.live());
  // nor once its live hair can't be made; the next settle tries again
  pace.frame(true, true, true);
  pace.hide();
  pace.frame(false, true, true);
  EXPECT_FALSE(pace.live());
  pace.frame(true, true, true);
  EXPECT_TRUE(pace.live());
}
