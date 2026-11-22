#include "engine/scene/model.hpp"
#include "engine/scene/strands.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <numeric>
#include <vector>

using fv::scene::Strands;

namespace {

void expectNear(const glm::vec3& actual, const glm::vec3& expected) {
  EXPECT_NEAR(glm::distance(actual, expected), 0.0f, 1e-5f)
      << "(" << actual.x << ", " << actual.y << ", " << actual.z << ") where (" << expected.x << ", " << expected.y
      << ", " << expected.z << ") was expected";
}

// Two strands hanging from either side of the roots' middle (the origin): one of three points at
// x = 1, one of two at x = -1, a tenth wide at the root and none at the tip
const std::vector<glm::vec3> kCage = {{1, 0, 0}, {1, -1, 0}, {1, -2, 0}, {-1, 0, 0}, {-1, -1, 0}};
Strands                      hanging(uint32_t pieces) {
  return {.start     = {0, 3, 5},
          .points    = {0, 1, 2, 3, 4},
          .halfWidth = {0.1f, 0.05f, 0.0f, 0.1f, 0.0f},
          .along     = {0.0f, 0.5f, 1.0f, 0.0f, 1.0f},
          .pieces    = pieces};
}

}  // namespace

TEST(Strands, ARibbonLiesAcrossItsStrandAndOutFromTheRootsFacingOut) {
  const Strands strands = hanging(1);
  ASSERT_TRUE(strands.firstProblem(kCage.size()).empty()) << strands.firstProblem(kCage.size());
  ASSERT_EQ(strands.drawnCount(), 10u);
  const auto drawn = fv::scene::expandStrands(strands, kCage);
  ASSERT_EQ(drawn.positions.size(), 10u);
  // down the strand at x = 1, out along +X: across it is Z, its face toward +X
  expectNear(drawn.positions[0], {1, 0, -0.1f});
  expectNear(drawn.positions[1], {1, 0, 0.1f});
  expectNear(drawn.positions[2], {1, -1, -0.05f});
  expectNear(drawn.normals[0], {1, 0, 0});
  // the other faces -X, its edges the other way about, each a reflection of the first's
  expectNear(drawn.normals[6], {-1, 0, 0});
  expectNear(drawn.positions[6], {-1, 0, 0.1f});
  // u across, v along
  EXPECT_EQ(drawn.texCoords[2], glm::vec2(0.0f, 0.5f));
  EXPECT_EQ(drawn.texCoords[3], glm::vec2(1.0f, 0.5f));
  // two triangles a segment, on the drawn vertices
  std::vector<uint32_t> triangles;
  for(size_t i = 0; i < strands.strandCount(); ++i)
    strands.appendTriangles(i, triangles);
  EXPECT_EQ(triangles.size(), 3u * 2u * 3u);
  EXPECT_EQ((std::vector<uint32_t>(triangles.begin(), triangles.begin() + 6)), (std::vector<uint32_t>{0, 1, 3, 0, 3, 2}));
}

TEST(Strands, InTwoPiecesASegmentsMiddleLiesOnItsChordAfterThePoints) {
  const Strands strands = hanging(2);
  // the points' 5 and the segments' 3 middles, two vertices each
  ASSERT_EQ(strands.drawnCount(), 16u);
  const auto drawn = fv::scene::expandStrands(strands, kCage);
  // the first strand's second segment's middle is the fifth point after the points: 5 + 1
  expectNear(drawn.positions[2 * 6], {1, -1.5f, -0.025f});
  EXPECT_EQ(drawn.texCoords[2 * 6], glm::vec2(0.0f, 0.75f));
  // the second strand's one segment comes after the first's two
  expectNear(drawn.positions[2 * 7 + 1], {-1, -0.5f, -0.05f});
  std::vector<uint32_t> triangles;
  strands.appendTriangles(1, triangles);
  EXPECT_EQ(triangles, (std::vector<uint32_t>{6, 7, 15, 6, 15, 14, 14, 15, 9, 14, 9, 8}));
}

TEST(Strands, AShiftedStrandRunsBesideItsPointsAcrossAndOutFromTheRoots) {
  Strands strands = hanging(2);
  // the first strand moved a tenth across it (+Z here) and two tenths out (+X), the second not
  strands.shift = std::vector<glm::vec2>(5, glm::vec2(0.0f));
  for(size_t c = 0; c < 3; ++c)
    strands.shift[c] = glm::vec2(0.1f, 0.2f);
  const auto drawn = fv::scene::expandStrands(strands, kCage);
  expectNear(drawn.positions[0], {1.2f, 0, 0.0f});  // its edges about (1.2, 0, 0.1)
  expectNear(drawn.positions[1], {1.2f, 0, 0.2f});
  expectNear(drawn.positions[2 * 5], {1.2f, -0.5f, 0.1f - 0.075f});  // its first middle, between its shifted points
  expectNear(drawn.positions[6], {-1, 0, 0.1f});
  strands.shift.pop_back();
  EXPECT_NE(strands.firstProblem(kCage.size()).find("shifts"), std::string::npos);
}

TEST(Strands, APosedModelsStrandsAreDrawnWhereItsSkinPutsThemAndWhatCantBeIsNamed) {
  fv::scene::Model model;
  model.materials = {{.name = "hair"}};
  model.nodes     = {{.name = "head"}};
  model.skins     = {{.joints = {0}, .inverseBinds = {glm::mat4(1.0f)}}};
  fv::scene::ModelVertices set;
  set.vertices.positions = kCage;
  set.skin               = 0u;
  set.influences         = {{.joints  = std::vector<glm::u16vec4>(kCage.size(), glm::u16vec4(0)),
                             .weights = std::vector<glm::vec4>(kCage.size(), glm::vec4(1, 0, 0, 0))}};
  set.strands            = std::make_shared<const Strands>(hanging(2));
  model.vertices.push_back(set);
  model.parts = {{.vertices = 0, .material = 0}};
  for(size_t i = 0; i < 2; ++i)
    set.strands->appendTriangles(i, model.parts[0].indices.edit());
  model.placements = {{.part = 0, .node = 0}};
  ASSERT_TRUE(model.firstProblem().empty()) << model.firstProblem();

  // the head moved up 2: the ribbons with it
  fv::scene::RenderScene drawn;
  fv::scene::flatten(model, {glm::translate(glm::mat4(1.0f), glm::vec3(0, 2, 0))}, glm::mat4(1.0f), drawn);
  ASSERT_EQ(drawn.vertices[0].positions.size(), 16u);
  expectNear(drawn.vertices[0].positions[1], {1, 2, 0.1f});
  EXPECT_TRUE(drawn.firstProblem().empty()) << drawn.firstProblem();

  fv::scene::Model lone    = model;
  Strands          one     = hanging(2);
  one.start                = {0, 1, 5};
  lone.vertices[0].strands = std::make_shared<const Strands>(one);
  EXPECT_NE(lone.firstProblem().find("fewer than two"), std::string::npos) << lone.firstProblem();
  fv::scene::Model past    = model;
  Strands          far     = hanging(2);
  far.points[4]            = 9;
  past.vertices[0].strands = std::make_shared<const Strands>(far);
  EXPECT_NE(past.firstProblem().find("point 9"), std::string::npos) << past.firstProblem();
}

TEST(Strands, StrandsThatSettleAreListedForTheRendererWithTheirCageAsPosed) {
  // the first strand settles, the second stays
  Strands settling    = hanging(2);
  settling.dynamics   = {Strands::Dynamics{}};
  settling.dynamicsOf = {0, Strands::kStill};
  ASSERT_TRUE(settling.settles());
  fv::scene::Model model;
  model.materials = {{.name = "hair"}};
  model.nodes     = {{.name = "head"}};
  model.skins     = {{.joints = {0}, .inverseBinds = {glm::mat4(1.0f)}}};
  fv::scene::ModelVertices set;
  set.vertices.positions = kCage;
  set.skin               = 0u;
  set.influences         = {{.joints  = std::vector<glm::u16vec4>(kCage.size(), glm::u16vec4(0)),
                             .weights = std::vector<glm::vec4>(kCage.size(), glm::vec4(1, 0, 0, 0))}};
  set.strands            = std::make_shared<const Strands>(settling);
  model.vertices.push_back(set);
  model.parts = {{.vertices = 0, .material = 0}};
  for(size_t i = 0; i < 2; ++i)
    set.strands->appendTriangles(i, model.parts[0].indices.edit());
  model.placements = {{.part = 0, .node = 0}};
  ASSERT_TRUE(model.firstProblem().empty()) << model.firstProblem();

  const glm::mat4        up = glm::translate(glm::mat4(1.0f), glm::vec3(0, 2, 0));
  fv::scene::RenderScene drawn;
  fv::scene::flatten(model, {up}, glm::mat4(1.0f), drawn, {.settleStrands = true});
  ASSERT_EQ(drawn.settling.size(), 1u);
  EXPECT_EQ(drawn.settling[0].vertices, 0u);
  EXPECT_EQ(drawn.settling[0].strands, model.vertices[0].strands);
  ASSERT_EQ(drawn.settling[0].cage.size(), kCage.size());
  expectNear(drawn.settling[0].cage[1], {1, 1, 0});  // posed with the head
  EXPECT_TRUE(drawn.firstProblem().empty()) << drawn.firstProblem();
  // unless the scene asks, none settles
  fv::scene::RenderScene still;
  fv::scene::flatten(model, {up}, glm::mat4(1.0f), still);
  EXPECT_TRUE(still.settling.empty());

  // a strand's dynamics that aren't there are named
  Strands lost    = settling;
  lost.dynamicsOf = {0, 3};
  EXPECT_NE(lost.firstProblem(kCage.size()).find("dynamics 3"), std::string::npos) << lost.firstProblem(kCage.size());
  lost.dynamicsOf = {0};
  EXPECT_NE(lost.firstProblem(kCage.size()).find("strands' dynamics"), std::string::npos) << lost.firstProblem(kCage.size());
}

TEST(Strands, BiasAndGainOfAHalfLeaveABlendAsItIsAndKeepItsEnds) {
  for(const float t : {0.0f, 0.25f, 0.5f, 0.8f, 1.0f})
    EXPECT_NEAR(fv::scene::biasGain(t, 0.5f, 0.5f), t, 1e-6f) << t;
  // a bias above a half leans the blend toward its end; its ends stay where they are
  EXPECT_GT(fv::scene::biasGain(0.5f, 0.8f, 0.5f), 0.5f);
  EXPECT_NEAR(fv::scene::biasGain(0.0f, 0.8f, 0.3f), 0.0f, 1e-6f);
  EXPECT_NEAR(fv::scene::biasGain(1.0f, 0.8f, 0.3f), 1.0f, 1e-6f);
  // outside [0, 1] it is taken at its end
  EXPECT_NEAR(fv::scene::biasGain(2.0f, 0.8f, 0.3f), 1.0f, 1e-6f);
}

TEST(Strands, AStrandsLevelOfDetailPlaceSpreadsAnyShareOverTheHair) {
  // a place is the strand's own, in [0, 1): its hash's top 24 bits over 2^24 (SplitMix64's finalizer of
  // its number and one), the same however often it is asked
  constexpr float kWhole = float(1 << 24);
  EXPECT_EQ(fv::scene::lodPlace(0), 14819496.0f / kWhole);
  EXPECT_EQ(fv::scene::lodPlace(1), 7239838.0f / kWhole);
  EXPECT_EQ(fv::scene::lodPlace(77), 12901680.0f / kWhole);
  EXPECT_EQ(fv::scene::lodPlace(100000), 3047055.0f / kWhole);
  // a share of the strands is below it, in every stretch of them: an eighth, within a third of that
  constexpr size_t kStretch = 4000;
  for(const size_t first : {size_t(0), size_t(50000)}) {
    size_t below = 0;
    for(size_t strand = first; strand < first + kStretch; ++strand)
      below += fv::scene::lodPlace(strand) < 0.125f ? 1 : 0;
    EXPECT_NEAR(double(below), kStretch / 8.0, kStretch / 24.0) << "from strand " << first;
  }
}

TEST(Strands, SortedByTheirLevelOfDetailTheLowestPlacesLeadTiesByTheirNumber) {
  // a group's worth of strands, among which some share a place: sorted as a stable sort by the place
  // sorts them, the strands of any share the head of the order
  constexpr size_t    kStrands = 100'000;
  std::vector<size_t> order(kStrands);
  std::iota(order.begin(), order.end(), size_t(0));
  std::vector<size_t> byPlace = order;
  std::ranges::stable_sort(byPlace, {}, [](size_t strand) { return fv::scene::lodPlace(strand); });
  fv::scene::sortByLod(order);
  EXPECT_EQ(order, byPlace);
  size_t ties = 0;
  for(size_t i = 0; i + 1 < order.size(); ++i) {
    ASSERT_LE(fv::scene::lodPlace(order[i]), fv::scene::lodPlace(order[i + 1]));
    if(fv::scene::lodPlace(order[i]) == fv::scene::lodPlace(order[i + 1])) {
      ++ties;
      EXPECT_LT(order[i], order[i + 1]);
    }
  }
  EXPECT_GT(ties, 0u);  // so the ties' order is seen
}
