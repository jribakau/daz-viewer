#include "engine/daz/formula.hpp"

#include <gtest/gtest.h>

using fv::daz::channelKey;
using fv::daz::channelOfUrl;
using fv::daz::ChannelValues;
using fv::daz::DsonFile;
using fv::daz::Formula;
using fv::daz::readFormula;

namespace {
std::shared_ptr<const DsonFile> parsed(const std::string& text) {
  auto file = DsonFile::parse({reinterpret_cast<const std::byte*>(text.data()), text.size()}, "data/morph.dsf");
  EXPECT_TRUE(file) << file.error();
  return *file;
}

// The formulas a file lists, read
std::vector<Formula> formulasOf(const std::string& text) {
  const auto           file = parsed(text);
  std::vector<Formula> out;
  for(const auto entry : file->root().at_key("formulas").get_array().value_unsafe())
    if(auto formula = readFormula(entry))
      out.push_back(std::move(*formula));
  return out;
}
}  // namespace

TEST(DazFormula, AUrlNamesItsFragmentsChannel) {
  EXPECT_EQ(channelOfUrl("hip:/data/Daz%203D/Genesis%209/Base/Genesis9.dsf#hip?center_point/x"), channelKey("hip", "center_point/x"));
  EXPECT_EQ(channelOfUrl("Genesis9:#Addy%20Florence%20Sultry-0xa6d66f7?value"),
            channelKey("Addy Florence Sultry-0xa6d66f7", "value"));
  EXPECT_EQ(channelOfUrl("l_upperarm:?rotation/x"), channelKey("l_upperarm", "rotation/x"));
  EXPECT_FALSE(channelOfUrl("Genesis9:#Smile"));
  EXPECT_NE(channelKey("hip", "rotation/x"), channelKey("hip", "rotation/y"));
}

TEST(DazFormula, AChannelIsItsOwnValuePlusItsSumsTimesItsMultsWithinItsLimits) {
  // Smile drives Mouth by half; Mouth drives Lips by twice; Lips is scaled by Shy, and clamped to 0.8
  const std::vector<Formula> formulas = formulasOf(R"({"formulas": [
    {"output": "F:#Mouth?value", "operations": [{"op": "push", "url": "F:#Smile?value"}, {"op": "push", "val": 0.5}, {"op": "mult"}]},
    {"output": "F:#Lips?value", "operations": [{"op": "push", "url": "F:#Mouth?value"}, {"op": "push", "val": 2}, {"op": "mult"}]},
    {"output": "F:#Lips?value", "stage": "mult", "operations": [{"op": "push", "val": 1}, {"op": "push", "url": "F:#Shy?value"}, {"op": "sub"}]},
    {"output": "F:#Loop?value", "operations": [{"op": "push", "url": "F:#Loop?value"}, {"op": "push", "val": 1}, {"op": "add"}]}]})");
  ASSERT_EQ(formulas.size(), 4u);
  ChannelValues values;
  for(const Formula& formula : formulas)
    values.add(formula);
  values.setOwn(channelKey("Smile", "value"), 1.0f);
  values.setOwn(channelKey("Shy", "value"), 0.25f);
  values.setOwn(channelKey("Lips", "value"), 0.1f);
  values.setLimits(channelKey("Lips", "value"), 0.0f, 0.8f);
  EXPECT_FLOAT_EQ(values.value(channelKey("Mouth", "value")), 0.5f);
  // (0.1 + 1) x 0.75 = 0.825, clamped
  EXPECT_FLOAT_EQ(values.value(channelKey("Lips", "value")), 0.8f);
  // a formula that reads its own channel reads its own value
  values.setOwn(channelKey("Loop", "value"), 2.0f);
  EXPECT_FLOAT_EQ(values.value(channelKey("Loop", "value")), 5.0f);
  EXPECT_FLOAT_EQ(values.value(channelKey("Unset", "value")), 0.0f);
}

TEST(DazFormula, ACorrectiveFollowsItsJointAlongASpline) {
  // a corrective that comes in as the elbow bends from 0 to 90 degrees, held beyond
  const std::vector<Formula> formulas = formulasOf(R"({"formulas": [
    {"output": "F:#pJCMElbow?value", "operations": [{"op": "push", "url": "l_forearm:#l_forearm?rotation/y"},
      {"op": "push", "val": [0, 0, 0, 0, 0]}, {"op": "push", "val": [90, 1, 0, 0, 0]}, {"op": "push", "val": 2}, {"op": "spline_tcb"}]},
    {"output": "F:#Stepped?value", "operations": [{"op": "push", "url": "l_forearm:#l_forearm?rotation/y"},
      {"op": "push", "val": [0, 0]}, {"op": "push", "val": [30, 3]}, {"op": "push", "val": [60, 0]}, {"op": "push", "val": 3}, {"op": "spline_linear"}]}]})");
  ASSERT_EQ(formulas.size(), 2u);
  for(const auto& [bend, expected, stepped] :
      {std::tuple(-20.0f, 0.0f, 0.0f), std::tuple(45.0f, 0.5f, 1.5f), std::tuple(120.0f, 1.0f, 0.0f)}) {
    ChannelValues values;
    for(const Formula& formula : formulas)
      values.add(formula);
    values.setOwn(channelKey("l_forearm", "rotation/y"), bend);
    EXPECT_NEAR(values.value(channelKey("pJCMElbow", "value")), expected, 1e-5f) << bend;
    EXPECT_NEAR(values.value(channelKey("Stepped", "value")), stepped, 1e-5f) << bend;
  }
}

TEST(DazFormula, ASplineThroughThreeKnotsEasesThroughTheMiddleOne) {
  const std::vector<Formula::Knot> knots = {{0, 0, 0, 0, 0}, {1, 1, 0, 0, 0}, {2, 0, 0, 0, 0}};
  EXPECT_FLOAT_EQ(fv::daz::spline(1.0f, knots, false), 1.0f);
  // Catmull-Rom's at its defaults: flat across the peak, so above the straight line halfway up
  EXPECT_GT(fv::daz::spline(0.5f, knots, false), 0.5f);
  EXPECT_FLOAT_EQ(fv::daz::spline(0.5f, knots, true), 0.5f);
  EXPECT_FLOAT_EQ(fv::daz::spline(5.0f, knots, false), 0.0f);
}
