// A curve's keys sampled, set, taken off and moved; a glTF clip's channels posing a model's nodes
#include "engine/scene/clip.hpp"

#include "engine/scene/model.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <gtest/gtest.h>

#include <numbers>

using fv::scene::Clip;
using fv::scene::ClipChannel;
using fv::scene::ClipInterpolation;
using fv::scene::ClipPath;
using fv::scene::Curve;
using fv::scene::Model;

TEST(Curve, GoesStraightBetweenKeysHoldsTheEndsAndAHeldKeyKeepsItsValue) {
  Curve curve{.keys = {{.time = 1.0f, .value = 10.0f}, {.time = 2.0f, .value = 30.0f, .held = true}, {.time = 3.0f, .value = 0.0f}}};
  EXPECT_FLOAT_EQ(curve.at(0.0f), 10.0f);  // the first before it
  EXPECT_FLOAT_EQ(curve.at(1.5f), 20.0f);
  EXPECT_FLOAT_EQ(curve.at(2.9f), 30.0f);  // held up to the next
  EXPECT_FLOAT_EQ(curve.at(4.0f), 0.0f);   // the last after it
  EXPECT_FLOAT_EQ(curve.end(), 3.0f);
  EXPECT_FLOAT_EQ(Curve{}.at(1.0f), 0.0f);
}

TEST(Curve, ASetKeyTakesTheOneAtItsTimeOrGoesInOrderAndOneMovedReplacesWhatIsThere) {
  Curve curve;
  curve.set(2.0f, 5.0f);
  curve.set(1.0f, 1.0f);
  curve.set(2.0004f, 7.0f);  // within a millisecond: the same key
  ASSERT_EQ(curve.keys.size(), 2u);
  EXPECT_FLOAT_EQ(curve.keys[0].time, 1.0f);
  EXPECT_FLOAT_EQ(curve.keys[1].value, 7.0f);
  EXPECT_TRUE(curve.move(2.0f, 1.0f));  // over the key at 1
  ASSERT_EQ(curve.keys.size(), 1u);
  EXPECT_FLOAT_EQ(curve.keys[0].value, 7.0f);
  EXPECT_FALSE(curve.move(5.0f, 6.0f));
  EXPECT_TRUE(curve.remove(1.0f));
  EXPECT_FALSE(curve.remove(1.0f));
  EXPECT_TRUE(curve.keys.empty());
}

namespace {
// A model of two nodes: a root a metre up, and a child of it half a metre out along x, doubled in size
Model twoNodes() {
  Model model;
  model.nodes.push_back({.name = "root", .local = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 0.0f))});
  model.nodes.push_back({.name   = "child",
                         .parent = 0,
                         .local  = glm::translate(glm::mat4(1.0f), glm::vec3(0.5f, 0.0f, 0.0f))
                                   * glm::scale(glm::mat4(1.0f), glm::vec3(2.0f))});
  return model;
}

glm::vec4 quatValue(const glm::quat& q) {
  return {q.x, q.y, q.z, q.w};
}
}  // namespace

TEST(ClipPose, AChannelMovesItsNodeFromItsRestAndLeavesTheOthersAsTheyAre) {
  const Model model = twoNodes();
  const float half  = std::numbers::pi_v<float> / 2.0f;
  Clip clip{.name = "Turn",
            .channels = {{.node  = 1,
                          .path  = ClipPath::Rotation,
                          .times = {1.0f, 3.0f},
                          .values = {quatValue(glm::quat(1, 0, 0, 0)), quatValue(glm::angleAxis(half, glm::vec3(0, 0, 1)))}}},
            .start = 1.0f,
            .end   = 3.0f};
  EXPECT_FLOAT_EQ(clip.duration(), 2.0f);
  // a second in, of two: halfway round, 45 degrees about z; its move and its scale its rest's
  const fv::scene::NodePose pose = clipPose(model, clip, 1.0f);
  ASSERT_EQ(pose.size(), 2u);
  EXPECT_EQ(pose[0], model.nodes[0].local);
  const glm::vec4 x = pose[1] * glm::vec4(1, 0, 0, 1);
  EXPECT_NEAR(x.x, 0.5f + 2.0f * std::cos(half / 2.0f), 1e-5f);
  EXPECT_NEAR(x.y, 2.0f * std::sin(half / 2.0f), 1e-5f);
  // past its end, its last key holds
  const glm::vec4 end = clipPose(model, clip, 10.0f)[1] * glm::vec4(1, 0, 0, 1);
  EXPECT_NEAR(end.x, 0.5f, 1e-5f);
  EXPECT_NEAR(end.y, 2.0f, 1e-5f);
}

TEST(ClipPose, AStepHoldsEachKeyAndASplineRunsThroughItsKeysByItsTangents) {
  const Model model = twoNodes();
  Clip        step{.channels = {{.node          = 0,
                                 .path          = ClipPath::Translation,
                                 .interpolation = ClipInterpolation::Step,
                                 .times         = {0.0f, 1.0f, 2.0f},
                                 .values = {glm::vec4(0, 0, 0, 0), glm::vec4(1, 0, 0, 0), glm::vec4(2, 0, 0, 0)}}},
                   .end      = 2.0f};
  EXPECT_FLOAT_EQ(clipPose(model, step, 0.99f)[0][3].x, 0.0f);
  EXPECT_FLOAT_EQ(clipPose(model, step, 1.5f)[0][3].x, 1.0f);
  // a spline from 0 to 1 with no slope at either end: smoothstep's half at half time, its own values on its keys
  Clip spline{.channels = {{.node          = 0,
                            .path          = ClipPath::Scale,
                            .interpolation = ClipInterpolation::CubicSpline,
                            .times         = {0.0f, 1.0f},
                            .values        = {glm::vec4(0), glm::vec4(1, 1, 1, 0), glm::vec4(0), glm::vec4(0),
                                              glm::vec4(3, 3, 3, 0), glm::vec4(0)}}},
              .end      = 1.0f};
  EXPECT_NEAR(clipPose(model, spline, 0.5f)[0][0].x, 2.0f, 1e-5f);
  EXPECT_NEAR(clipPose(model, spline, 1.0f)[0][1].y, 3.0f, 1e-5f);
  // keys and values that don't agree move nothing
  Clip broken = step;
  broken.channels[0].values.pop_back();
  EXPECT_EQ(clipPose(model, broken, 1.5f)[0], model.nodes[0].local);
}

TEST(ClipPose, ANodesRestComesApartIntoWhatMakesItAMirrorItsSignOnX) {
  const glm::quat           turn  = glm::angleAxis(0.3f, glm::normalize(glm::vec3(1, 2, 3)));
  const glm::mat4           local = glm::translate(glm::mat4(1.0f), glm::vec3(1, 2, 3)) * glm::mat4_cast(turn)
                                    * glm::scale(glm::mat4(1.0f), glm::vec3(-2, 3, 4));
  const fv::scene::NodeRest rest  = fv::scene::restOf(local);
  EXPECT_NEAR(rest.translation.z, 3.0f, 1e-5f);
  EXPECT_NEAR(rest.scale.x, -2.0f, 1e-5f);
  EXPECT_NEAR(rest.scale.z, 4.0f, 1e-5f);
  EXPECT_NEAR(std::abs(glm::dot(rest.rotation, turn)), 1.0f, 1e-5f);
}
