#include "engine/session/session_draw.hpp"
#include "engine/session/session_props.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>

using fv::doc::Prop;
using fv::doc::Scene;
using fv::session::detail::DrawCache;
using fv::session::detail::DrawStats;

namespace {

// A figure of two sets on a skin of two joints (an arm and a head, under a root) and a rigid hat
std::shared_ptr<const fv::scene::Model> figure() {
  auto model         = std::make_shared<fv::scene::Model>();
  model->materials   = {{.name = "arm"}, {.name = "head"}, {.name = "hat"}};
  model->nodes       = {{.name = "root"}, {.name = "arm", .parent = 0u}, {.name = "head", .parent = 0u}};
  model->skins       = {{.joints = {1, 2}, .inverseBinds = {glm::mat4(1.0f), glm::mat4(1.0f)}}};
  const auto skinned = [](uint16_t joint, float x) {
    fv::scene::ModelVertices set;
    set.vertices.positions = {{x, 0, 0}, {x + 1, 0, 0}, {x, 1, 0}};
    set.skin               = 0u;
    set.influences         = {{.joints  = std::vector<glm::u16vec4>(3, glm::u16vec4(joint, 0, 0, 0)),
                               .weights = std::vector<glm::vec4>(3, glm::vec4(1, 0, 0, 0))}};
    return set;
  };
  fv::scene::ModelVertices hat;
  hat.vertices.positions = {{0, 2, 0}, {1, 2, 0}, {0, 3, 0}};
  model->vertices        = {skinned(0, 0.0f), skinned(1, 5.0f), hat};
  model->parts           = {{.vertices = 0, .indices = {0, 1, 2}, .material = 0},
                            {.vertices = 1, .indices = {0, 1, 2}, .material = 1},
                            {.vertices = 2, .indices = {0, 1, 2}, .material = 2}};
  model->placements      = {{.part = 0, .node = 1}, {.part = 1, .node = 2}, {.part = 2, .node = 0}};
  return model;
}

std::shared_ptr<const Scene> withPlacement(const Scene& scene, uint32_t id, glm::vec3 to) {
  Prop moved                  = *scene.find(id);
  moved.placement.translation = to;
  return fv::doc::withProp(scene, moved);
}

}  // namespace

TEST(DrawCache, AVersionDrawsItsPropsPlacedAndAMoveRemakesNoneOfThem) {
  const auto model = figure();
  auto       first = std::make_shared<Scene>();
  first->props.push_back({.id = 1, .name = "her", .model = model});
  first->props.push_back({.id = 2, .name = "him", .model = model, .placement = {.translation = {3, 0, 0}}});
  DrawCache  cache;
  DrawStats  stats;
  const auto drawn = cache.flatten(*first, stats);
  ASSERT_TRUE(drawn->firstProblem().empty()) << drawn->firstProblem();
  EXPECT_EQ(drawn->vertices.size(), 6u);
  EXPECT_EQ(stats.sets, 6u);
  EXPECT_EQ(stats.setsMade, 4u);  // the skinned ones; the hat is its model's own
  EXPECT_EQ(drawn->placements[3].prop, 2u);
  EXPECT_EQ(drawn->placements[3].toWorld, glm::translate(glm::mat4(1.0f), glm::vec3(3, 0, 0)));  // skinned, placed by its prop

  // him moved: nothing made, every set the same object, his placements moved
  DrawStats  movedStats;
  const auto moved = cache.flatten(*withPlacement(*first, 2, {0, 0, 4}), movedStats);
  EXPECT_EQ(movedStats.setsMade, 0u);
  for(size_t set = 0; set < 6; ++set)
    EXPECT_EQ(moved->vertices.item(set), drawn->vertices.item(set)) << "set " << set;
  EXPECT_EQ(moved->placements[3].toWorld, glm::translate(glm::mat4(1.0f), glm::vec3(0, 0, 4)));
  const fv::scene::Bounds bounds = cache.boundsOf(*moved);
  EXPECT_EQ(bounds.max.z, moved->bounds().max.z);
}

TEST(DrawCache, APoseRemakesTheSetsItMovesAndAHiddenPropIsKeptForWhenItShows) {
  const auto model = figure();
  auto       first = std::make_shared<Scene>();
  first->props.push_back({.id = 1, .name = "her", .model = model});
  first->props.push_back({.id = 2, .name = "chair", .model = model, .placement = {.translation = {3, 0, 0}}});
  DrawCache  cache;
  DrawStats  stats;
  const auto drawn = cache.flatten(*first, stats);

  // her arm raised: her arm made again, her head and hat and the chair shared
  Prop posed = *first->find(1);
  posed.pose = {glm::mat4(1.0f), glm::rotate(glm::mat4(1.0f), 0.5f, glm::vec3(0, 0, 1)), glm::mat4(1.0f)};
  const std::shared_ptr<const Scene> second = fv::doc::withProp(*first, posed);
  DrawStats                          posedStats;
  const auto                         after = cache.flatten(*second, posedStats);
  EXPECT_EQ(posedStats.setsMade, 1u);
  EXPECT_NE(after->vertices.item(0), drawn->vertices.item(0));
  for(size_t set = 1; set < 6; ++set)
    EXPECT_EQ(after->vertices.item(set), drawn->vertices.item(set)) << "set " << set;

  // the chair hidden, then shown again: drawn as it was, nothing made
  Prop hidden                              = *second->find(2);
  hidden.shown                             = false;
  const std::shared_ptr<const Scene> third = fv::doc::withProp(*second, hidden);
  DrawStats                          hiddenStats;
  const auto                         whileHidden = cache.flatten(*third, hiddenStats);
  EXPECT_EQ(whileHidden->vertices.size(), 3u);
  // what it drew said, the same objects, for the GPU to keep what it made of them
  ASSERT_EQ(whileHidden->hidden.vertices.size(), 3u);
  for(size_t set = 0; set < 3; ++set)
    EXPECT_EQ(whileHidden->hidden.vertices[set], drawn->vertices.item(set + 3)) << "set " << set;
  Prop shown  = *third->find(2);
  shown.shown = true;
  DrawStats  shownStats;
  const auto again = cache.flatten(*fv::doc::withProp(*third, shown), shownStats);
  EXPECT_EQ(shownStats.setsMade, 0u);
  for(size_t set = 3; set < 6; ++set)
    EXPECT_EQ(again->vertices.item(set), drawn->vertices.item(set)) << "set " << set;
  EXPECT_TRUE(again->hidden.vertices.empty());
}

TEST(DrawCache, ALightPropIsLitAtItsLampGroupsLevelAndWhatSurfacesGiveOffAtTheGlows) {
  auto glowing                   = std::make_shared<fv::scene::Model>(*figure());
  glowing->materials[2].emissive = glm::vec3(1.0f);
  auto first                     = std::make_shared<Scene>();
  first->props.push_back({.id = 1, .name = "her", .model = glowing});
  const fv::scene::Light light{.intensity = 3.0f};
  first->props.push_back({.id    = 2,
                          .kind  = Prop::Kind::Light,
                          .name  = "lamp",
                          .model = fv::session::detail::lightModel("lamp", light),
                          .light = fv::doc::PropLight{.light = light, .group = 1}});
  fv::scene::LightMix mix;
  mix[fv::scene::LightMix::Group::Lamps2].stops = 1.0f;   // its group: twice the light
  mix[fv::scene::LightMix::Group::Lamps].on     = false;  // another's: none of it
  mix[fv::scene::LightMix::Group::Glow].tint    = glm::vec3(0.5f, 1.0f, 1.0f);
  DrawCache  cache;
  DrawStats  stats;
  const auto drawn = cache.flatten(*first, stats, {.mix = mix});
  ASSERT_EQ(drawn->lights.size(), 1u);
  EXPECT_FLOAT_EQ(drawn->lights[0].light.intensity, 6.0f);
  EXPECT_FLOAT_EQ(drawn->materials[2].emissive.x, 0.5f);
  EXPECT_FLOAT_EQ(drawn->materials[2].emissive.y, 1.0f);

  // the mix moved back: drawn as it is, its flattens shared
  DrawStats  plainStats;
  const auto plain = cache.flatten(*first, plainStats);
  EXPECT_EQ(plainStats.setsMade, 0u);
  EXPECT_FLOAT_EQ(plain->lights[0].light.intensity, 3.0f);
  EXPECT_FLOAT_EQ(plain->materials[2].emissive.x, 1.0f);
}

TEST(DrawCache, APropNotIsolatedIsKeptAsAHiddenOneIs) {
  const auto model = figure();
  auto       first = std::make_shared<Scene>();
  first->props.push_back({.id = 1, .name = "her", .model = model});
  first->props.push_back({.id = 2, .name = "chair", .model = model, .placement = {.translation = {3, 0, 0}}});
  DrawCache  cache;
  DrawStats  stats;
  const auto drawn = cache.flatten(*first, stats);

  DrawStats  soloStats;
  const auto solo = cache.flatten(*first, soloStats, {.isolated = {1}});
  EXPECT_EQ(solo->vertices.size(), 3u);
  EXPECT_EQ(solo->hidden.vertices.size(), 3u);  // the chair's, kept
  const std::map<uint32_t, fv::scene::Bounds> byProp = cache.boundsByProp(*solo);
  EXPECT_EQ(byProp.size(), 1u);
  EXPECT_TRUE(byProp.contains(1));

  DrawStats  backStats;
  const auto back = cache.flatten(*first, backStats);
  EXPECT_EQ(backStats.setsMade, 0u);
  for(size_t set = 0; set < 6; ++set)
    EXPECT_EQ(back->vertices.item(set), drawn->vertices.item(set)) << "set " << set;
}

TEST(DrawCache, ItsMaterialsAreTheDocumentsAndAnEditOfThemRemakesNoGeometry) {
  const auto model = figure();
  auto       first = std::make_shared<Scene>();
  first->props.push_back({.id = 1, .name = "her", .model = model});
  DrawCache  cache;
  DrawStats  stats;
  const auto drawn = cache.flatten(*first, stats);

  fv::scene::MaterialSet set{.materials = model->materials};
  set.materials[2].roughness = 0.25f;
  Prop edited                = *first->find(1);
  edited.materials           = std::make_shared<const fv::doc::PropMaterials>(
      fv::doc::PropMaterials{.drawn = std::make_shared<const fv::scene::MaterialSet>(set)});
  DrawStats  editedStats;
  const auto after = cache.flatten(*fv::doc::withProp(*first, edited), editedStats);
  EXPECT_EQ(editedStats.setsMade, 0u);
  EXPECT_EQ(after->materials[2].roughness, 0.25f);
  for(size_t v = 0; v < 3; ++v)
    EXPECT_EQ(after->vertices.item(v), drawn->vertices.item(v));
}
