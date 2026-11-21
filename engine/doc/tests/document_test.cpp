#include "engine/doc/document.hpp"

#include <gtest/gtest.h>

#include <cmath>

using fv::doc::Prop;
using fv::doc::Scene;

namespace {

fv::scene::Transform at(glm::vec3 translation) {
  return {.translation = translation};
}

float distance(const glm::mat4& world, glm::vec3 point) {
  return glm::distance(glm::vec3(world[3]), point);
}

}  // namespace

TEST(Document, APropStandsWhereItsParentsPutIt) {
  Scene scene;
  scene.props.push_back({.id = 2, .parent = 1, .name = "chair", .placement = at({0, 0, 2})});  // before its parent
  scene.props.push_back({.id = 1, .name = "room", .placement = at({1, 0, 0})});
  fv::scene::Transform turned = at({0, 1, 0});
  turned.setEuler({0.0f, 90.0f, 0.0f});
  scene.props.push_back({.id = 3, .parent = 2, .name = "cup", .placement = turned});

  EXPECT_NEAR(distance(fv::doc::toWorld(scene, scene.props[1]), {1, 0, 0}), 0.0f, 1e-6f);
  EXPECT_NEAR(distance(fv::doc::toWorld(scene, scene.props[0]), {1, 0, 2}), 0.0f, 1e-6f);
  const glm::mat4 cup = fv::doc::toWorld(scene, scene.props[2]);
  EXPECT_NEAR(distance(cup, {1, 1, 2}), 0.0f, 1e-6f);
  // turned a quarter about Y: its +X now points down -Z
  EXPECT_NEAR(glm::distance(glm::vec3(cup[0]), glm::vec3(0, 0, -1)), 0.0f, 1e-6f);
}

TEST(Document, APropIsDrawnWhenItAndEveryPropItStandsInAreShown) {
  Scene scene;
  scene.props.push_back({.id = 1, .name = "group", .shown = false});
  scene.props.push_back({.id = 2, .parent = 1, .name = "in it"});
  scene.props.push_back({.id = 3, .name = "beside it"});
  EXPECT_FALSE(fv::doc::drawn(scene, scene.props[0]));
  EXPECT_FALSE(fv::doc::drawn(scene, scene.props[1]));
  EXPECT_TRUE(fv::doc::drawn(scene, scene.props[2]));
}

TEST(Document, ALoopOfParentsEndsWhereItCloses) {
  Scene scene;
  scene.props.push_back({.id = 1, .parent = 2, .placement = at({1, 0, 0})});
  scene.props.push_back({.id = 2, .parent = 1, .placement = at({0, 1, 0})});
  const glm::mat4 world = fv::doc::toWorld(scene, scene.props[0]);  // returns
  EXPECT_TRUE(std::isfinite(world[3].x));
  EXPECT_TRUE(fv::doc::drawn(scene, scene.props[0]));
}

TEST(Document, AnEditIsANewVersionThatSharesTheModels) {
  auto model = std::make_shared<const fv::scene::Model>();
  auto first = std::make_shared<Scene>();
  first->props.push_back({.id = 1, .name = "a", .model = model});
  first->props.push_back({.id = 2, .name = "b", .model = model});

  Prop moved                                = *first->find(2);
  moved.placement                           = at({0, 0, 5});
  const std::shared_ptr<const Scene> second = fv::doc::withProp(*first, moved);
  EXPECT_NE(second.get(), first.get());
  EXPECT_EQ(first->find(2)->placement.translation, glm::vec3(0.0f));  // the first as it was
  EXPECT_EQ(second->find(2)->placement.translation, glm::vec3(0, 0, 5));
  EXPECT_EQ(second->find(1)->model, model);  // shared, not copied
  EXPECT_EQ(second->find(2)->model, model);
  EXPECT_EQ(second->find(3), nullptr);
}

TEST(Document, ATurnTypedInReadsBackAsTyped) {
  fv::scene::Transform transform;
  transform.setEuler({0.0f, 135.0f, 0.0f});  // glm's angles for this turn would be (180, 45, 180)
  EXPECT_EQ(transform.eulerDeg, glm::vec3(0.0f, 135.0f, 0.0f));
  fv::scene::Transform same;
  same.setRotation(transform.rotation);
  EXPECT_NEAR(std::abs(glm::dot(same.rotation, transform.rotation)), 1.0f, 1e-6f);
  EXPECT_NEAR(glm::distance(same.matrix()[0], transform.matrix()[0]), 0.0f, 1e-5f);
}
