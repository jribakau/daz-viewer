#include "engine/daz/shape_preset.hpp"

#include <gtest/gtest.h>

#include <fstream>

using fv::daz::AssetStore;
using fv::daz::Library;

namespace {
std::filesystem::path library() {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_daz_shape_preset"
                                     / testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::create_directories(path / "Presets");
  return path;
}
void write(const std::string& file, const std::string& text) {
  std::ofstream(library() / file, std::ios::binary) << text;
}
}  // namespace

TEST(DazShapePreset, ItsDialsAndBonesAreItsAnimationsLastKeys) {
  write("Presets/Heavy.duf", R"({"asset_info": {"type": "preset_shape"}, "scene": {"animations": [
    {"url": "name://@selection#FBMHeavy:?value", "keys": [[0, 0.25], [1, 0.5]]},
    {"url": "name://@selection#body_bs_Switch:?value", "keys": [[0, true]]},
    {"url": "name://@selection/l_thigh:?scale/x/value", "keys": [[0, 1.2]]},
    {"url": "name://@selection:?scale/general/value", "keys": [[0, 1.05]]},
    {"url": "Genesis9:/data/Daz%203D/Genesis%209/Base/Genesis9.dsf#r_thigh?rotation/z/value", "keys": [[0, -4]]},
    {"url": "name://@selection/head:?extra/studio_node_channels/channels/Visible/value", "keys": [[0, false]]},
    {"url": "name://Hair#Longer:?value", "keys": [[0, 1]]},
    {"url": "name://@selection#Nothing:?value", "keys": []}]}})");
  AssetStore store(Library({library()}));
  const auto preset = fv::daz::readShapePreset(store, "Presets/Heavy.duf");
  ASSERT_TRUE(preset) << preset.error();
  EXPECT_EQ(preset->dials, (std::vector<std::pair<std::string, float>>{{"FBMHeavy", 0.5f}, {"body_bs_Switch", 1.0f}}));
  ASSERT_EQ(preset->pose.size(), 3u);
  EXPECT_EQ(preset->pose[0], (fv::daz::PoseValue{.bone = "l_thigh", .motion = fv::daz::Motion::Scale, .axis = 0, .value = 1.2f}));
  EXPECT_EQ(preset->pose[1],
            (fv::daz::PoseValue{.bone = "", .motion = fv::daz::Motion::Scale, .axis = fv::daz::kGeneralAxis, .value = 1.05f}));
  EXPECT_EQ(preset->pose[2],
            (fv::daz::PoseValue{.bone = "r_thigh", .motion = fv::daz::Motion::Rotation, .axis = 2, .value = -4.0f}));
  // the hair's dial and the head's hiding: a worn item's to set, a node's to show or hide
  EXPECT_EQ(preset->unread, 0u);
  ASSERT_EQ(preset->nodeDials.size(), 1u);
  EXPECT_EQ(preset->nodeDials[0].node, "Hair");
  EXPECT_EQ(preset->nodeDials[0].modifier, "Longer");
  EXPECT_EQ(preset->nodeDials[0].value, 1.0f);
  EXPECT_EQ(preset->shown, (std::vector<std::pair<std::string, bool>>{{"head", false}}));

  write("Presets/Empty.duf", R"({"asset_info": {"type": "preset_shape"}, "scene": {}})");
  EXPECT_FALSE(fv::daz::readShapePreset(store, "Presets/Empty.duf"));
  EXPECT_FALSE(fv::daz::readShapePreset(store, "Presets/Missing.duf"));
}
