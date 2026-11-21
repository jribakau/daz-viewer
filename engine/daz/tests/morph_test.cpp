#include "engine/daz/morph.hpp"

#include <gtest/gtest.h>

#include <fstream>

using fv::daz::AssetStore;
using fv::daz::indexMorphs;
using fv::daz::Library;

namespace {
std::filesystem::path library() {
  return std::filesystem::path(testing::TempDir()) / "fv_daz_morph";
}
void write(const std::string& file, const std::string& text) {
  const std::filesystem::path path = library() / file;
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}
}  // namespace

TEST(DazMorph, AFiguresMorphsFolderIsIndexedOnceItsDialsByIdNameAndFile) {
  // a shape with deltas that moves a joint, and a controller that dials it; a file of another kind
  write("data/Figure/Morphs/Maker/Long Arms.dsf", R"({"modifier_library": [{"id": "LongArms-0x1", "name": "Long Arms", "parent": "#Figure",
      "channel": {"id": "value", "value": 0, "min": 0, "max": 1, "clamped": true},
      "formulas": [{"output": "arm:#arm?center_point/x", "operations": [{"op": "push", "url": "Figure:#LongArms-0x1?value"}, {"op": "push", "val": 10}, {"op": "mult"}]},
                   {"output": "arm:#arm?end_point/x", "operations": [{"op": "push", "url": "Figure:#LongArms-0x1?value"}, {"op": "push", "val": 20}, {"op": "mult"}]}],
      "morph": {"vertex_count": 6, "deltas": {"count": 2, "values": [[2, 100, 0, 0], [5, 100, 0, 0], [9, 1, 1, 1]]}}}]})");
  write("data/Figure/Morphs/Maker/ctrl.dsf", R"({"modifier_library": [{"id": "CTRL-0x2", "name": "Reach",
      "channel": {"id": "value", "current_value": 0.5},
      "formulas": [{"output": "Figure:#LongArms-0x1?value", "operations": [{"op": "push", "url": "Figure:#CTRL-0x2?value"}]}]}]})");
  write("data/Figure/Morphs/Maker/notes.txt", "not a morph");
  AssetStore store(Library({library()}));
  const auto index = indexMorphs(store, "data/Figure/Morphs");
  ASSERT_TRUE(index);
  EXPECT_EQ(index->files, 2u);
  EXPECT_EQ(index->unread, 0u);
  ASSERT_EQ(index->dials.size(), 2u);
  const fv::daz::MorphDial* arms = index->find("long arms");  // by its name, whatever the case
  ASSERT_TRUE(arms);
  EXPECT_EQ(arms->id, "LongArms-0x1");
  EXPECT_EQ(arms->file, "data/Figure/Morphs/Maker/Long Arms.dsf");
  EXPECT_EQ(arms->vertexCount, 6u);
  EXPECT_EQ(arms->limits, std::pair(0.0f, 1.0f));
  EXPECT_EQ(index->find("CTRL-0x2")->value, 0.5f);  // by id, its current value
  EXPECT_EQ(index->find("ctrl")->name, "Reach");    // by its file
  EXPECT_FALSE(index->find("Short Arms"));
  // the joint's centre and the dial's, not the end point, which nothing reads
  EXPECT_EQ(index->formulas.size(), 2u);
  // kept for the next figure that asks
  EXPECT_EQ(indexMorphs(store, "data/Figure/Morphs").get(), index.get());

  const auto deltas = fv::daz::readDeltas(store, *arms);
  ASSERT_TRUE(deltas) << deltas.error();
  ASSERT_EQ(deltas->size(), 2u);  // the one past the mesh left out
  EXPECT_EQ((*deltas)[1].first, 5u);
  EXPECT_EQ((*deltas)[1].second, glm::vec3(100, 0, 0));
}
