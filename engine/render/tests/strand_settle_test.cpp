#include "engine/render/strand_settle.hpp"

#include "engine/scene/strands.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>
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
                           tables.halfWidth.data(), tables.shift.data(), positions.data(), normals.data());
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
