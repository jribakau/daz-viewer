#include "engine/scene/model.hpp"

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>

using fv::scene::flatten;
using fv::scene::Model;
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

// A triangle on a skin of one joint (node 1, under node 0 at y = 1, bound where it stands), and a
// rigid triangle placed at node 0
Model skinnedAndRigid() {
  Model model;
  model.name      = "two";
  model.materials = {{.name = "a"}, {.name = "b"}};
  model.nodes     = {{.name = "root", .parent = std::nullopt, .local = moved({0, 1, 0})},
                     {.name = "joint", .parent = 0u, .local = glm::mat4(1.0f)}};
  // the joint's bind: where it stands, (0, 1, 0)
  model.skins = {{.joints = {1}, .inverseBinds = {moved({0, -1, 0})}}};
  fv::scene::ModelVertices skinned;
  skinned.vertices.positions = {{0, 1, 0}, {1, 1, 0}, {0, 2, 0}};
  skinned.skin               = 0u;
  skinned.influences         = {
      {.joints = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}}, .weights = {{1, 0, 0, 0}, {1, 0, 0, 0}, {0, 0, 0, 0}}}};
  fv::scene::ModelVertices rigid;
  rigid.vertices.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
  model.vertices           = {skinned, rigid};
  model.parts = {{.vertices = 0, .indices = {0, 1, 2}, .material = 0}, {.vertices = 1, .indices = {0, 1, 2}, .material = 1}};
  model.placements = {{.part = 0, .node = 1}, {.part = 1, .node = 0}};
  return model;
}

}  // namespace

TEST(Model, AtRestASkinPosesNothingAndARigidPartStandsAtItsNode) {
  const Model model = skinnedAndRigid();
  ASSERT_TRUE(model.firstProblem().empty()) << model.firstProblem();
  RenderScene scene;
  flatten(model, {}, glm::mat4(1.0f), scene);
  ASSERT_EQ(scene.vertices.size(), 2u);
  expectNear(scene.vertices[0].positions[1], {1, 1, 0});  // the bind is where the joint stands
  ASSERT_EQ(scene.placements.size(), 2u);
  EXPECT_EQ(scene.placements[0].toWorld, glm::mat4(1.0f));   // skinned: posed into the world already
  EXPECT_EQ(scene.placements[1].toWorld, moved({0, 1, 0}));  // rigid: at its node
}

TEST(Model, APoseMovesWhatItsJointsHoldAndAVertexWithoutWeightStays) {
  const Model         model = skinnedAndRigid();
  fv::scene::NodePose pose  = {model.nodes[0].local, moved({2, 0, 0})};  // the joint 2 along X
  RenderScene         scene;
  flatten(model, pose, glm::mat4(1.0f), scene);
  expectNear(scene.vertices[0].positions[0], {2, 1, 0});
  expectNear(scene.vertices[0].positions[1], {3, 1, 0});
  expectNear(scene.vertices[0].positions[2], {0, 2, 0});  // no weight: where the file put it
  expectNear(scene.vertices[1].positions[1], {1, 0, 0});  // the rigid set as the file has it: its placement puts it
}

TEST(Model, APoseTurnsTheNormalsAndTangentsItsJointsHold) {
  Model model                         = skinnedAndRigid();
  model.vertices[0].vertices.normals  = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
  model.vertices[0].vertices.tangents = {{1, 0, 0, -1}, {1, 0, 0, -1}, {1, 0, 0, -1}};
  ASSERT_TRUE(model.firstProblem().empty()) << model.firstProblem();
  // the joint a quarter turn about +Y, where it stands: +Z turns to +X, and +X to -Z
  fv::scene::NodePose pose = {model.nodes[0].local, glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(0, 1, 0))};
  RenderScene scene;
  flatten(model, pose, glm::mat4(1.0f), scene);
  const fv::scene::Vertices& posed = scene.vertices[0];
  expectNear(posed.normals[0], {1, 0, 0});
  expectNear(glm::vec3(posed.tangents[0]), {0, 0, -1});
  EXPECT_EQ(posed.tangents[0].w, -1.0f);                // its handedness kept
  expectNear(glm::vec3(posed.tangents[2]), {1, 0, 0});  // no weight: as the file has it

  model.vertices[0].vertices.tangents.pop_back();  // not one a position
  EXPECT_NE(model.firstProblem().find("tangents"), std::string::npos) << model.firstProblem();
}

TEST(Model, ItIsPlacedInTheWorldAndAppendedAfterWhatIsThere) {
  const Model model = skinnedAndRigid();
  RenderScene scene;
  flatten(model, {}, glm::mat4(1.0f), scene);
  flatten(model, {}, moved({0, 0, 5}), scene);  // a second prop of the same model, 5 along Z
  ASSERT_EQ(scene.vertices.size(), 4u);
  ASSERT_EQ(scene.parts.size(), 4u);
  ASSERT_EQ(scene.materials.size(), 4u);
  EXPECT_EQ(scene.parts[2].vertices, 2u);  // numbered on from the first's
  EXPECT_EQ(scene.parts[3].material, 3u);
  EXPECT_EQ(scene.placements[2].part, 2u);
  expectNear(scene.vertices[2].positions[1], {1, 1, 5});  // the skin follows the prop
  EXPECT_EQ(scene.placements[3].toWorld, moved({0, 1, 5}));
  EXPECT_TRUE(scene.firstProblem().empty()) << scene.firstProblem();
}

TEST(Model, ItsPlacementsSayWhichPropAndNodePlacedThem) {
  const Model model = skinnedAndRigid();
  RenderScene scene;
  flatten(model, {}, glm::mat4(1.0f), scene, {.prop = 7});
  flatten(model, {}, moved({0, 0, 5}), scene, {.prop = 9});
  ASSERT_EQ(scene.placements.size(), 4u);
  EXPECT_EQ(scene.placements[0].prop, 7u);
  EXPECT_EQ(scene.placements[1].prop, 7u);
  EXPECT_EQ(scene.placements[2].prop, 9u);
  EXPECT_EQ(scene.placements[3].prop, 9u);
  // the model's own nodes, skinned or not: the skinned part's at the joint, the rigid one's at the root
  EXPECT_EQ(scene.placements[0].node, 1u);
  EXPECT_EQ(scene.placements[1].node, 0u);
  EXPECT_EQ(scene.placements[3].node, 0u);
  RenderScene none;
  flatten(model, {}, glm::mat4(1.0f), none);
  EXPECT_EQ(none.placements[0].prop, 0u);  // a model placed for no prop
}

TEST(Model, WhatItCantPoseOrDrawIsNamed) {
  Model parentAfter = skinnedAndRigid();
  std::swap(parentAfter.nodes[0], parentAfter.nodes[1]);
  parentAfter.nodes[0].parent = 1u;
  parentAfter.nodes[1].parent = std::nullopt;
  EXPECT_NE(parentAfter.firstProblem().find("before its parent"), std::string::npos) << parentAfter.firstProblem();

  Model badJoint                                 = skinnedAndRigid();
  badJoint.vertices[0].influences[0].joints[1].x = 3;
  EXPECT_NE(badJoint.firstProblem().find("joint 3"), std::string::npos) << badJoint.firstProblem();

  Model noBinds                 = skinnedAndRigid();
  noBinds.skins[0].inverseBinds = {};
  EXPECT_NE(noBinds.firstProblem().find("inverse bind"), std::string::npos) << noBinds.firstProblem();

  Model badPlacement              = skinnedAndRigid();
  badPlacement.placements[0].node = 9;
  EXPECT_NE(badPlacement.firstProblem().find("node 9"), std::string::npos) << badPlacement.firstProblem();

  Model badLight  = skinnedAndRigid();
  badLight.lights = {{.node = 7}};
  EXPECT_NE(badLight.firstProblem().find("node 7"), std::string::npos) << badLight.firstProblem();
}

TEST(Model, ALightStandsWhereItsNodeIsPosedAndShinesDownItsMinusZ) {
  Model model  = skinnedAndRigid();
  model.lights = {{.light = {.type = fv::scene::Light::Type::Spot, .intensity = 20.0f}, .node = 1}};
  // the joint turned a quarter turn about +Y: its -Z toward -X
  const fv::scene::NodePose pose = {model.nodes[0].local, glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(0, 1, 0))};
  RenderScene scene;
  flatten(model, pose, moved({0, 0, 5}), scene);
  ASSERT_EQ(scene.lights.size(), 1u);
  EXPECT_EQ(scene.lights[0].light, model.lights[0].light);
  expectNear(scene.lights[0].position, {0, 1, 5});
  expectNear(scene.lights[0].direction, {-1, 0, 0});
  // scaled, it still points one unit long; scaled to nothing, it points nowhere and is left out
  RenderScene scaled;
  flatten(model, {}, glm::scale(glm::mat4(1.0f), glm::vec3(3.0f)), scaled);
  expectNear(scaled.lights[0].direction, {0, 0, -1});
  RenderScene none;
  flatten(model, {}, glm::scale(glm::mat4(1.0f), glm::vec3(0.0f)), none);
  EXPECT_TRUE(none.lights.empty());
}

TEST(Model, ItsImagesAreSharedOnceAndItsMaterialsReadThemWhereTheyLand) {
  Model model = skinnedAndRigid();
  auto  image = std::make_shared<const fv::scene::Image>(
      fv::scene::Image{.format = 37, .width = 1, .height = 1, .levels = {std::vector<std::byte>(4)}});  // a VkFormat's number
  model.images                              = {image};
  model.materials[1].baseColorTexture.image = 0u;
  model.materials[0].normalTexture.image    = 0u;
  model.vertices[1].vertices.texCoords      = {{0, 0}, {1, 0}, {0, 1}};
  ASSERT_TRUE(model.firstProblem().empty()) << model.firstProblem();
  RenderScene scene;
  flatten(model, {}, glm::mat4(1.0f), scene);
  flatten(model, {}, moved({0, 0, 5}), scene);
  ASSERT_EQ(scene.images.size(), 1u);  // once, however many times its model is flattened
  EXPECT_EQ(scene.images[0], image);   // shared, not copied
  EXPECT_EQ(scene.materials[1].baseColorTexture.image, 0u);
  EXPECT_EQ(scene.materials[3].baseColorTexture.image, 0u);
  EXPECT_EQ(scene.materials[2].normalTexture.image, 0u);
  EXPECT_FALSE(scene.materials[2].baseColorTexture.image.has_value());
  EXPECT_EQ(scene.vertices[3].texCoords.size(), 3u);
  Model other  = model;
  other.images = {std::make_shared<const fv::scene::Image>(*image)};  // alike, but an image of its own
  flatten(other, {}, glm::mat4(1.0f), scene);
  ASSERT_EQ(scene.images.size(), 2u);
  EXPECT_EQ(scene.materials[5].baseColorTexture.image, 1u);  // numbered on from the first's
  EXPECT_EQ(scene.materials[4].normalTexture.image, 1u);
  EXPECT_TRUE(scene.firstProblem().empty()) << scene.firstProblem();

  model.materials[0].metallicRoughnessTexture.image = 5u;  // an image it hasn't
  EXPECT_FALSE(model.firstProblem().empty());
  model.materials[0].metallicRoughnessTexture.image.reset();
  model.vertices[1].vertices.texCoords.pop_back();  // not one a position
  EXPECT_FALSE(model.firstProblem().empty());
}

// A point a metre out from a bone that twists a third of a turn, held half by the bone and half by
// its parent: a blend of their matrices pulls it in to half its distance from the axis, their dual
// quaternions' keeps it out
TEST(Model, ADualQuaternionShareKeepsATwistingJointsVolume) {
  Model model;
  model.nodes = {{.name = "parent"}, {.name = "bone", .parent = 0u}};
  model.skins = {{.joints = {0, 1}, .inverseBinds = {glm::mat4(1.0f), glm::mat4(1.0f)}}};
  fv::scene::ModelVertices set;
  set.vertices.positions = {{0, 1, 0}, {0, 1, 0}};
  set.vertices.normals   = {{0, 1, 0}, {0, 1, 0}};
  set.skin               = 0u;
  set.influences     = {{.joints = {{0, 1, 0, 0}, {0, 1, 0, 0}}, .weights = {{0.5f, 0.5f, 0, 0}, {0.5f, 0.5f, 0, 0}}}};
  set.dualQuaternion = {0.0f, 1.0f};  // the first linear, the second all dual quaternion
  model.vertices     = {set};
  model.parts        = {{.vertices = 0, .indices = {0, 1, 0}}};
  model.materials    = {{.name = "a"}};
  ASSERT_TRUE(model.firstProblem().empty()) << model.firstProblem();
  // the bone a third of a turn about X, and the whole figure at twice its size
  const fv::scene::NodePose pose = {glm::scale(glm::mat4(1.0f), glm::vec3(2.0f)),
                                    glm::rotate(glm::mat4(1.0f), glm::radians(120.0f), glm::vec3(1, 0, 0))};
  RenderScene               scene;
  flatten(model, pose, glm::mat4(1.0f), scene);
  // linear: halfway between where each joint takes it, a metre from the axis where two were
  EXPECT_NEAR(glm::length(glm::vec2(scene.vertices[0].positions[0].y, scene.vertices[0].positions[0].z)), 1.0f, 1e-5f);
  // dual quaternion: turned by the halfway turn, 60 degrees, at twice the size
  const glm::vec3 halfway(0, std::cos(glm::radians(60.0f)), std::sin(glm::radians(60.0f)));
  expectNear(scene.vertices[0].positions[1], 2.0f * halfway);
  expectNear(scene.vertices[0].normals[1], halfway);

  model.vertices[0].dualQuaternion.pop_back();  // not one a position
  EXPECT_NE(model.firstProblem().find("dual quaternion"), std::string::npos) << model.firstProblem();
}

TEST(Model, ItIsDrawnWithTheDocumentsMaterialsInPlaceOfItsOwnEachPartKnownByItsPlace) {
  Model model  = skinnedAndRigid();
  model.images = {std::make_shared<const fv::scene::Image>()};
  // its materials as the document has them: edited, reading an image the model hasn't
  fv::scene::MaterialSet made;
  made.materials                     = {{.name = "a", .roughness = 0.25f}, {.name = "b", .roughness = 0.75f}};
  made.materials[1].baseColorTexture = {.image = 1};
  made.images                        = {model.images[0], std::make_shared<const fv::scene::Image>()};
  RenderScene into;
  into.materials.push_back({.name = "before"});
  flatten(model, {}, glm::mat4(1.0f), into, {.prop = 7, .materials = &made});
  ASSERT_EQ(into.materials.size(), 3u);
  EXPECT_FLOAT_EQ(into.materials[1].roughness, 0.25f);
  EXPECT_FLOAT_EQ(into.materials[2].roughness, 0.75f);
  ASSERT_EQ(into.images.size(), 2u);
  EXPECT_EQ(into.images[*into.materials[2].baseColorTexture.image], made.images[1]);
  // a pick that meets a placement learns which of the model's parts it is
  ASSERT_EQ(into.placements.size(), 2u);
  for(size_t p = 0; p < into.placements.size(); ++p)
    EXPECT_EQ(into.placements[p].modelPart, model.placements[p].part);
  // with none, its own
  RenderScene own;
  flatten(model, {}, glm::mat4(1.0f), own);
  EXPECT_FLOAT_EQ(own.materials[0].roughness, model.materials[0].roughness);
}

// A worn item hidden: its vertex sets aren't posed or put in the scene, its parts neither, its lights dark;
// what is drawn knows its parts by their place in the model all the same
TEST(Model, WhatItHidesIsLeftOutWholeItsLightsDark) {
  Model model  = skinnedAndRigid();
  model.lights = {{.light = {.type = fv::scene::Light::Type::Spot, .intensity = 20.0f}, .node = 1},
                  {.light = {.type = fv::scene::Light::Type::Point, .intensity = 5.0f}, .node = 0}};
  RenderScene before;
  before.vertices.resize(1, {.positions = {{0, 0, 0}}});  // what was there, which it goes after
  const uint32_t hidden[] = {0}, dark[] = {0};
  flatten(model, {}, glm::mat4(1.0f), before, {.prop = 7, .hidden = hidden, .hiddenLights = dark});
  ASSERT_TRUE(before.firstProblem().empty()) << before.firstProblem();
  // the rigid triangle alone, after what was there
  ASSERT_EQ(before.vertices.size(), 2u);
  expectNear(before.vertices[1].positions[1], {1, 0, 0});
  ASSERT_EQ(before.parts.size(), 1u);
  EXPECT_EQ(before.parts[0].vertices, 1u);
  ASSERT_EQ(before.placements.size(), 1u);
  EXPECT_EQ(before.placements[0].part, 0u);
  EXPECT_EQ(before.placements[0].modelPart, 1u);  // a click on it still names the model's part
  ASSERT_EQ(before.lights.size(), 1u);
  EXPECT_EQ(before.lights[0].light.type, fv::scene::Light::Type::Point);
}
