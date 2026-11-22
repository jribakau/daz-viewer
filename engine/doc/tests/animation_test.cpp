// The user's keys: set, taken off and moved, a prop's placement between two; which clip of a model plays,
// and how long the timeline is
#include "engine/doc/animation.hpp"

#include "engine/doc/document.hpp"

#include <gtest/gtest.h>

#include <numbers>

using fv::doc::BoneChannel;
using fv::doc::BoneValue;
using fv::doc::Keys;
using fv::scene::Transform;

namespace {
Transform at(float x, float turnDegrees) {
  Transform t;
  t.translation = glm::vec3(x, 0.0f, 0.0f);
  t.setEuler(glm::vec3(0.0f, turnDegrees, 0.0f));
  return t;
}
const BoneChannel kBend{.bone = "l_forearm", .motion = 0, .axis = 2};
const BoneChannel kTwist{.bone = "l_forearm", .motion = 0, .axis = 0};
}  // namespace

TEST(Keys, APlacementBetweenTwoKeysGoesStraightAndTurnsTheShortWay) {
  const std::vector<fv::doc::PlacementKey> keys{{.time = 1.0f, .placement = at(0.0f, 0.0f)},
                                                {.time = 3.0f, .placement = at(2.0f, 90.0f)}};
  const Transform                          half = fv::doc::placementAt(keys, 2.0f);
  EXPECT_NEAR(half.translation.x, 1.0f, 1e-5f);
  EXPECT_NEAR(half.eulerDeg.y, 45.0f, 1e-3f);
  EXPECT_EQ(fv::doc::placementAt(keys, 0.0f), keys.front().placement);
  EXPECT_EQ(fv::doc::placementAt(keys, 9.0f), keys.back().placement);
}

TEST(Keys, AKeyAtATimeTakesTheOneThereAndEachChannelKeepsItsOwnTimes) {
  Keys keys = fv::doc::keyedAt({}, 1.0f, at(1.0f, 0.0f), std::vector<BoneValue>{{.channel = kBend, .value = 30.0f}});
  keys = fv::doc::keyedAt(std::move(keys), 2.0f, std::nullopt, std::vector<BoneValue>{{.channel = kTwist, .value = 10.0f}});
  keys = fv::doc::keyedAt(std::move(keys), 1.0005f, at(5.0f, 0.0f), std::vector<BoneValue>{{.channel = kBend, .value = 60.0f}});
  ASSERT_EQ(keys.placement.size(), 1u);
  EXPECT_FLOAT_EQ(keys.placement[0].placement.translation.x, 5.0f);
  ASSERT_EQ(keys.pose.size(), 2u);
  EXPECT_EQ(keys.pose[0].first, kTwist);  // in the channels' order
  ASSERT_EQ(keys.pose[1].second.keys.size(), 1u);
  EXPECT_FLOAT_EQ(keys.pose[1].second.keys[0].value, 60.0f);
  EXPECT_EQ(keys.times(), (std::vector<float>{1.0f, 2.0f}));
  EXPECT_FLOAT_EQ(keys.end(), 2.0f);
}

TEST(Keys, TakenOffAtATimeAChannelLeftWithoutKeysGoesAndMovedTheyGoOverWhatIsThere) {
  Keys keys = fv::doc::keyedAt({}, 1.0f, at(1.0f, 0.0f), std::vector<BoneValue>{{.channel = kBend, .value = 30.0f}});
  keys = fv::doc::keyedAt(std::move(keys), 2.0f, at(2.0f, 0.0f), std::vector<BoneValue>{{.channel = kTwist, .value = 10.0f}});
  const Keys moved = fv::doc::movedKeys(keys, 1.0f, 2.0f);
  ASSERT_EQ(moved.placement.size(), 1u);
  EXPECT_FLOAT_EQ(moved.placement[0].placement.translation.x, 1.0f);  // the moved one's, over the one at 2
  EXPECT_EQ(moved.times(), std::vector<float>{2.0f});
  const Keys without = fv::doc::withoutKeysAt(keys, 2.0f);
  EXPECT_EQ(without.placement.size(), 1u);
  ASSERT_EQ(without.pose.size(), 1u);  // the twist's only key went, and it with it
  EXPECT_EQ(without.pose[0].first, kBend);
  EXPECT_TRUE(fv::doc::withoutKeysAt(without, 1.0f).empty());
}

TEST(Animation, AModelsFirstClipPlaysUnlessItsPropSaysAnotherOrNoneAndTheTimelineIsTheLongest) {
  auto model = std::make_shared<fv::scene::Model>();
  model->clips.push_back({.name = "Walk", .start = 0.5f, .end = 2.5f});
  model->clips.push_back({.name = "Run", .end = 1.0f});
  fv::doc::Scene scene;
  scene.props.push_back({.id = 1, .model = model});
  EXPECT_EQ(fv::doc::playingClip(scene.props[0]), &model->clips[0]);
  EXPECT_TRUE(fv::doc::animated(scene.props[0]));
  EXPECT_FLOAT_EQ(fv::doc::timelineEnd(scene), 2.0f);
  scene.props[0].animation = std::make_shared<fv::doc::Animation>(fv::doc::Animation{.clip = 1});
  EXPECT_EQ(fv::doc::playingClip(scene.props[0]), &model->clips[1]);
  EXPECT_FLOAT_EQ(fv::doc::timelineEnd(scene), 1.0f);
  // none plays: the keys of another prop are the timeline
  scene.props[0].animation = std::make_shared<fv::doc::Animation>(fv::doc::Animation{.clip = fv::doc::kNoClip});
  EXPECT_FALSE(fv::doc::animated(scene.props[0]));
  scene.props.push_back({.id = 2});
  scene.props[1].animation =
      std::make_shared<fv::doc::Animation>(fv::doc::Animation{.keys = fv::doc::keyedAt({}, 4.0f, at(0.0f, 0.0f), {})});
  EXPECT_FLOAT_EQ(fv::doc::timelineEnd(scene), 4.0f);
}

TEST(Animation, AFiguresDazAnimationMovesItOnlyOnceItIsRead) {
  fv::doc::Scene scene;
  scene.props.push_back({.id = 1});
  // as a scene file names it, not read yet (or a VaM clip): kept, moving nothing
  auto named = std::make_shared<fv::doc::FigureAnimation>(fv::doc::FigureAnimation{.name = "Walk", .time = 1.5f});
  scene.props[0].animation = std::make_shared<fv::doc::Animation>(fv::doc::Animation{.figure = named});
  EXPECT_FALSE(fv::doc::movingFigure(scene.props[0]));
  EXPECT_FALSE(fv::doc::animated(scene.props[0]));
  EXPECT_FLOAT_EQ(fv::doc::timelineEnd(scene), 0.0f);
}
