#include "engine/scene/flat_prop.hpp"
#include "engine/scene/strands.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>

using fv::scene::FlatProp;
using fv::scene::flattenProp;
using fv::scene::Model;
using fv::scene::placeProp;
using fv::scene::RenderScene;

namespace {

void expectNear(const glm::vec3& actual, const glm::vec3& expected) {
  EXPECT_NEAR(glm::distance(actual, expected), 0.0f, 1e-5f)
      << "(" << actual.x << ", " << actual.y << ", " << actual.z << ") where (" << expected.x << ", " << expected.y
      << ", " << expected.z << ") was expected";
}

glm::mat4 moved(const glm::vec3& by) {
  return glm::translate(glm::mat4(1.0f), by);
}

// A figure of three vertex sets: an arm skinned to joint 1 (under the root, at y = 1), a head skinned to
// joint 2 (under the root too), and a rigid hat at the root; one material each
Model figure() {
  Model model;
  model.materials    = {{.name = "arm"}, {.name = "head"}, {.name = "hat"}};
  model.nodes        = {{.name = "root", .parent = std::nullopt, .local = moved({0, 1, 0})},
                        {.name = "arm", .parent = 0u, .local = glm::mat4(1.0f)},
                        {.name = "head", .parent = 0u, .local = glm::mat4(1.0f)}};
  model.skins        = {{.joints = {1, 2}, .inverseBinds = {moved({0, -1, 0}), moved({0, -1, 0})}}};
  const auto skinned = [](uint16_t joint, float x) {
    fv::scene::ModelVertices set;
    set.vertices.positions = {{x, 1, 0}, {x + 1, 1, 0}, {x, 2, 0}};
    set.skin               = 0u;
    set.influences         = {{.joints  = std::vector<glm::u16vec4>(3, glm::u16vec4(joint, 0, 0, 0)),
                               .weights = std::vector<glm::vec4>(3, glm::vec4(1, 0, 0, 0))}};
    return set;
  };
  fv::scene::ModelVertices hat;
  hat.vertices.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
  model.vertices         = {skinned(0, 0.0f), skinned(1, 5.0f), hat};
  model.parts            = {{.vertices = 0, .indices = {0, 1, 2}, .material = 0},
                            {.vertices = 1, .indices = {0, 1, 2}, .material = 1},
                            {.vertices = 2, .indices = {0, 1, 2}, .material = 2}};
  model.placements       = {{.part = 0, .node = 1}, {.part = 1, .node = 2}, {.part = 2, .node = 0}};
  return model;
}

// The world's positions of `scene`'s vertex set `set` placed by its first placement
std::vector<glm::vec3> placedPositions(const RenderScene& scene, uint32_t set) {
  for(const fv::scene::Placement& placement : scene.placements)
    if(scene.parts[placement.part].vertices == set) {
      std::vector<glm::vec3> out;
      for(const glm::vec3& p : scene.vertices[set].positions)
        out.push_back(glm::vec3(placement.toWorld * glm::vec4(p, 1.0f)));
      return out;
    }
  return {};
}

}  // namespace

TEST(FlatProp, InPlaceItsSkinIsPosedInItsOwnSpaceAndPlacedWhereFlattenPutsIt) {
  const Model model = figure();
  ASSERT_TRUE(model.firstProblem().empty()) << model.firstProblem();
  const glm::mat4 toWorld = glm::rotate(moved({3, 0, -2}), glm::radians(30.0f), glm::vec3(0, 1, 0));
  const fv::scene::NodePose pose = {model.nodes[0].local, glm::rotate(glm::mat4(1.0f), glm::radians(40.0f), glm::vec3(0, 0, 1)),
                                    moved({0, 0.5f, 0})};
  RenderScene world, inPlace;
  fv::scene::flatten(model, pose, toWorld, world, {.prop = 4});
  fv::scene::flatten(model, pose, toWorld, inPlace, {.prop = 4, .skinInPlace = true});
  ASSERT_TRUE(inPlace.firstProblem().empty()) << inPlace.firstProblem();
  ASSERT_EQ(inPlace.vertices.size(), world.vertices.size());
  for(uint32_t set = 0; set < 3; ++set) {
    const std::vector<glm::vec3> a = placedPositions(world, set), b = placedPositions(inPlace, set);
    ASSERT_EQ(a.size(), b.size());
    for(size_t v = 0; v < a.size(); ++v)
      expectNear(b[v], a[v]);
  }
  // in place, a skinned set is placed by the prop's transform, flattened otherwise in the world already
  EXPECT_EQ(world.placements[0].toWorld, glm::mat4(1.0f));
  EXPECT_EQ(inPlace.placements[0].toWorld, toWorld);
  EXPECT_TRUE(inPlace.vertices[0].posed);
  EXPECT_FALSE(inPlace.vertices[2].posed);
  EXPECT_EQ(inPlace.placements[0].prop, 4u);
}

TEST(FlatProp, ASetDrawnAsItIsIsTheModelsOwn) {
  const auto model = std::make_shared<const Model>(figure());
  const auto flat  = flattenProp(*model, {}, glm::mat4(1.0f), {.skinInPlace = true});
  // the hat: no skin, no subdivision, no strands, so not copied
  EXPECT_EQ(flat->scene.vertices.item(2).get(), &model->vertices[2].vertices);
  EXPECT_NE(flat->scene.vertices.item(0).get(), &model->vertices[0].vertices);
}

TEST(FlatProp, AFlattenSharesWhatItsJointsAndItsModelLeftAsTheyWere) {
  const Model model = figure();
  const auto  first = flattenProp(model, {}, glm::mat4(1.0f), {.skinInPlace = true});
  // the same again: every set shared
  const auto again = flattenProp(model, {}, glm::mat4(1.0f), {.skinInPlace = true}, first.get());
  for(size_t set = 0; set < 3; ++set)
    EXPECT_EQ(again->scene.vertices.item(set), first->scene.vertices.item(set)) << "set " << set;

  // the arm's joint turned: the arm made again, the head and the hat shared
  const fv::scene::NodePose armUp = {model.nodes[0].local, glm::rotate(glm::mat4(1.0f), glm::radians(20.0f), glm::vec3(0, 0, 1)),
                                     model.nodes[2].local};
  const auto posed = flattenProp(model, armUp, glm::mat4(1.0f), {.skinInPlace = true}, again.get());
  EXPECT_NE(posed->scene.vertices.item(0), again->scene.vertices.item(0));
  EXPECT_EQ(posed->scene.vertices.item(1), again->scene.vertices.item(1));
  EXPECT_EQ(posed->scene.vertices.item(2), again->scene.vertices.item(2));

  // moved in the world in place: nothing made again, its placements moved
  const auto moved5 = flattenProp(model, armUp, moved({0, 0, 5}), {.skinInPlace = true}, posed.get());
  for(size_t set = 0; set < 3; ++set)
    EXPECT_EQ(moved5->scene.vertices.item(set), posed->scene.vertices.item(set)) << "set " << set;
  RenderScene scene;
  placeProp(*moved5, moved({0, 0, 5}), scene);
  expectNear(placedPositions(scene, 1)[0], {5, 1, 5});

  // a reshape that made the head again (another object of the model's), its arm shared
  Model                    reshaped = model;
  fv::scene::ModelVertices head     = model.vertices[1];
  head.vertices.positions[0].x += 0.25f;
  reshaped.vertices.replace(1, head);
  const auto after = flattenProp(reshaped, armUp, moved({0, 0, 5}), {.skinInPlace = true}, moved5.get());
  EXPECT_EQ(after->scene.vertices.item(0), moved5->scene.vertices.item(0));
  EXPECT_NE(after->scene.vertices.item(1), moved5->scene.vertices.item(1));
  expectNear(after->scene.vertices[1].positions[0], {5.25f, 1, 0});
}

TEST(FlatProp, PlacedTwiceItsPartsAndMaterialsAreNumberedOnAndItsIndicesShared) {
  const Model model = figure();
  const auto  flat  = flattenProp(model, {}, glm::mat4(1.0f), {.prop = 2, .skinInPlace = true});
  RenderScene scene;
  placeProp(*flat, glm::mat4(1.0f), scene);
  placeProp(*flat, moved({0, 0, 5}), scene);
  ASSERT_TRUE(scene.firstProblem().empty()) << scene.firstProblem();
  ASSERT_EQ(scene.parts.size(), 6u);
  EXPECT_EQ(scene.parts[4].vertices, 4u);
  EXPECT_EQ(scene.parts[4].material, 4u);
  EXPECT_EQ(scene.placements[5].part, 5u);
  EXPECT_TRUE(scene.parts[4].indices.shares(model.parts[1].indices));
  EXPECT_EQ(scene.vertices.item(3), scene.vertices.item(0));  // one set, placed twice
}

TEST(FlatProp, InPlaceASettlingSetIsPosedInTheWorldAndMadeAgainWhenItsPropMoves) {
  Model model = figure();
  // strands on the head's joint, the first settling
  const std::vector<glm::vec3> cage = {{1, 0, 0}, {1, -1, 0}, {1, -2, 0}, {-1, 0, 0}, {-1, -1, 0}};
  fv::scene::Strands           strands{.start      = {0, 3, 5},
                                       .points     = {0, 1, 2, 3, 4},
                                       .halfWidth  = {0.1f, 0.05f, 0.0f, 0.1f, 0.0f},
                                       .along      = {0.0f, 0.5f, 1.0f, 0.0f, 1.0f},
                                       .pieces     = 2,
                                       .dynamics   = {fv::scene::Strands::Dynamics{}},
                                       .dynamicsOf = {0, fv::scene::Strands::kStill}};
  fv::scene::ModelVertices     hair;
  hair.vertices.positions = cage;
  hair.skin               = 0u;
  hair.influences         = {{.joints  = std::vector<glm::u16vec4>(cage.size(), glm::u16vec4(1, 0, 0, 0)),
                              .weights = std::vector<glm::vec4>(cage.size(), glm::vec4(1, 0, 0, 0))}};
  hair.strands            = std::make_shared<const fv::scene::Strands>(strands);
  model.vertices.push_back(hair);
  model.parts.push_back({.vertices = 3, .material = 1});
  for(size_t i = 0; i < 2; ++i)
    hair.strands->appendTriangles(i, model.parts[3].indices.edit());
  model.placements.push_back({.part = 3, .node = 2});
  ASSERT_TRUE(model.firstProblem().empty()) << model.firstProblem();

  const auto here = flattenProp(model, {}, moved({0, 0, 1}), {.settleStrands = true, .skinInPlace = true});
  ASSERT_EQ(here->scene.settling.size(), 1u);
  EXPECT_EQ(here->scene.settling[0].vertices, 3u);
  expectNear(here->scene.settling[0].cage[0], {1, 0, 1});  // in the world, where it settles
  RenderScene scene;
  placeProp(*here, moved({0, 0, 1}), scene);
  EXPECT_EQ(scene.placements[3].toWorld, glm::mat4(1.0f));  // placed where it is
  EXPECT_EQ(scene.placements[1].toWorld, moved({0, 0, 1}));
  ASSERT_TRUE(scene.firstProblem().empty()) << scene.firstProblem();

  // the prop moved: its settling set made again in the world, the rest shared
  const auto there = flattenProp(model, {}, moved({0, 0, 2}), {.settleStrands = true, .skinInPlace = true}, here.get());
  EXPECT_NE(there->scene.vertices.item(3), here->scene.vertices.item(3));
  EXPECT_EQ(there->scene.vertices.item(1), here->scene.vertices.item(1));
  expectNear(there->scene.settling[0].cage[0], {1, 0, 2});
  // flattened again where it was: shared, its cage with it
  const auto still = flattenProp(model, {}, moved({0, 0, 2}), {.settleStrands = true, .skinInPlace = true}, there.get());
  EXPECT_EQ(still->scene.vertices.item(3), there->scene.vertices.item(3));
  ASSERT_EQ(still->scene.settling.size(), 1u);
  EXPECT_EQ(still->scene.settling[0].cage, there->scene.settling[0].cage);
}

TEST(FlatProp, AHiddenSetIsNeitherMadeNorPlacedAndWhatWasMadeOfItIsKeptForWhenItShows) {
  Model model  = figure();
  model.lights = {{.light = {.intensity = 2.0f}, .node = 0}, {.light = {.intensity = 3.0f}, .node = 2}};
  const std::vector<uint32_t> head = {1}, headLight = {1};
  // the head hidden from the first: not made, an empty stand-in, its part, placement and light left out
  const auto hidden = flattenProp(model, {}, glm::mat4(1.0f), {.hidden = head, .hiddenLights = headLight, .skinInPlace = true});
  EXPECT_EQ(hidden->made, 1u);  // the arm; the hat is its model's own
  EXPECT_TRUE(hidden->sets[1].hidden);
  EXPECT_TRUE(hidden->sets[1].unmade);
  ASSERT_EQ(hidden->scene.lights.size(), 1u);
  EXPECT_EQ(hidden->scene.lights[0].light.intensity, 2.0f);
  RenderScene scene;
  placeProp(*hidden, glm::mat4(1.0f), scene);
  ASSERT_TRUE(scene.firstProblem().empty()) << scene.firstProblem();
  EXPECT_EQ(scene.vertices.size(), 2u);
  EXPECT_EQ(scene.parts.size(), 2u);
  ASSERT_EQ(scene.placements.size(), 2u);
  EXPECT_EQ(scene.parts[scene.placements[1].part].material, 2u);  // the hat's, numbered as the model's
  EXPECT_TRUE(scene.hidden.vertices.empty());                     // nothing made of it to keep

  // shown: made, the rest shared
  const auto shown = flattenProp(model, {}, glm::mat4(1.0f), {.skinInPlace = true}, hidden.get());
  EXPECT_EQ(shown->made, 1u);
  EXPECT_EQ(shown->scene.vertices.item(0), hidden->scene.vertices.item(0));
  EXPECT_EQ(shown->scene.lights.size(), 2u);

  // hidden again, as it stands: kept, not placed, said to be kept; shown again, shared
  const auto again = flattenProp(model, {}, glm::mat4(1.0f), {.hidden = head, .skinInPlace = true}, shown.get());
  EXPECT_EQ(again->made, 0u);
  EXPECT_FALSE(again->sets[1].unmade);
  RenderScene whileHidden;
  placeProp(*again, glm::mat4(1.0f), whileHidden);
  EXPECT_EQ(whileHidden.vertices.size(), 2u);
  ASSERT_EQ(whileHidden.hidden.vertices.size(), 1u);
  EXPECT_EQ(whileHidden.hidden.vertices[0], shown->scene.vertices.item(1));
  const auto back = flattenProp(model, {}, glm::mat4(1.0f), {.skinInPlace = true}, again.get());
  EXPECT_EQ(back->made, 0u);
  EXPECT_EQ(back->scene.vertices.item(1), shown->scene.vertices.item(1));

  // posed while hidden: not made, so made once it shows
  const fv::scene::NodePose nod = {model.nodes[0].local, model.nodes[1].local,
                                   glm::rotate(glm::mat4(1.0f), glm::radians(10.0f), glm::vec3(1, 0, 0))};
  const auto posed = flattenProp(model, nod, glm::mat4(1.0f), {.hidden = head, .skinInPlace = true}, again.get());
  EXPECT_EQ(posed->made, 0u);
  EXPECT_TRUE(posed->sets[1].unmade);
  const auto shownPosed = flattenProp(model, nod, glm::mat4(1.0f), {.skinInPlace = true}, posed.get());
  EXPECT_EQ(shownPosed->made, 1u);
  EXPECT_NE(shownPosed->scene.vertices.item(1), shown->scene.vertices.item(1));
}

TEST(FlatProp, AnItemTakenOffLeavesTheSetsAfterItShared) {
  const Model model = figure();
  const auto  first = flattenProp(model, {}, glm::mat4(1.0f), {.skinInPlace = true});
  // the arm taken off (as daz::takeOffItems does): the head and the hat a place down, the same objects
  Model taken = model;
  taken.vertices.erase(0);
  taken.parts      = {{.vertices = 0, .indices = model.parts[1].indices, .material = 1},
                      {.vertices = 1, .indices = model.parts[2].indices, .material = 2}};
  taken.placements = {{.part = 0, .node = 2}, {.part = 1, .node = 0}};
  ASSERT_TRUE(taken.firstProblem().empty()) << taken.firstProblem();
  const auto after = flattenProp(taken, {}, glm::mat4(1.0f), {.skinInPlace = true}, first.get());
  EXPECT_EQ(after->made, 0u);
  EXPECT_EQ(after->scene.vertices.item(0), first->scene.vertices.item(1));
  EXPECT_EQ(after->scene.vertices.item(1), first->scene.vertices.item(2));
}

TEST(FlatProp, BoundsByPropAreEachPropsOwnAndTogetherTheScenes) {
  const Model            model = figure();
  fv::scene::BoundsCache cache;
  const auto             her = flattenProp(model, {}, glm::mat4(1.0f), {.prop = 1, .skinInPlace = true});
  const auto             him = flattenProp(model, {}, moved({4, 0, 0}), {.prop = 2, .skinInPlace = true});
  RenderScene            both, hers;
  placeProp(*her, glm::mat4(1.0f), both);
  placeProp(*him, glm::rotate(moved({4, 0, 0}), 0.5f, glm::vec3(0, 1, 0)), both);
  placeProp(*her, glm::mat4(1.0f), hers);
  const std::map<uint32_t, fv::scene::Bounds> byProp = cache.boundsByProp(both);
  ASSERT_EQ(byProp.size(), 2u);
  expectNear(byProp.at(1).min, hers.bounds().min);
  expectNear(byProp.at(1).max, hers.bounds().max);
  const fv::scene::Bounds whole = cache.boundsOf(both);
  expectNear(whole.min, both.bounds().min);
  expectNear(whole.max, both.bounds().max);
}

TEST(FlatProp, BoundsKeptForWhatIsSharedAreTheScenesOwn) {
  const Model            model = figure();
  fv::scene::BoundsCache cache;
  const auto             flat = flattenProp(model, {}, glm::mat4(1.0f), {.skinInPlace = true});
  for(const glm::mat4& at : {glm::mat4(1.0f), moved({2, 0, 0}), glm::rotate(moved({0, 3, 0}), 0.7f, glm::vec3(1, 0, 0)),
                             glm::scale(moved({-1, 0, 0}), glm::vec3(2.0f))}) {
    RenderScene scene;
    placeProp(*flat, at, scene);
    placeProp(*flat, moved({0, 0, 9}), scene);
    const fv::scene::Bounds kept = cache.boundsOf(scene), whole = scene.bounds();
    expectNear(kept.min, whole.min);
    expectNear(kept.max, whole.max);
  }
}
