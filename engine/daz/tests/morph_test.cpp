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

TEST(DazMorph, ADialTakesItsIdOverAnAliasOfIt) {
  // Genesis 9's alias_head_ files name a dial by its own id, and come first
  write("data/Aliased/Morphs/FACS/alias_head_facs_bs_Dilate.dsf", R"({"modifier_library": [{"id": "facs_bs_Dilate",
      "name": "facs_bs_Dilate", "channel": {"id": "value", "type": "alias", "label": "Dilate", "target_channel": "Figure:#facs_bs_Dilate?value"}}]})");
  write("data/Aliased/Morphs/FACS/facs_bs_Dilate.dsf", R"({"modifier_library": [{"id": "facs_bs_Dilate",
      "name": "facs_bs_Dilate", "channel": {"id": "value", "type": "float", "label": "Dilate", "value": 0, "min": -1, "max": 1}}]})");
  AssetStore store(Library({library()}));
  const auto index = indexMorphs(store, "data/Aliased/Morphs");
  ASSERT_TRUE(index);
  ASSERT_EQ(index->dials.size(), 1u);
  const fv::daz::MorphDial* dilate = index->find("facs_bs_Dilate");
  ASSERT_TRUE(dilate);
  EXPECT_EQ(dilate->type, "float");
  EXPECT_EQ(dilate->file, "data/Aliased/Morphs/FACS/facs_bs_Dilate.dsf");
  EXPECT_EQ(index->find("facs_bs_dilate"), dilate);  // by its file's stem too
}

TEST(DazMorph, AFoldersIndexIsKeptOnDiskAndAFileReadAgainOnlyOnceItChanges) {
  const std::filesystem::path cache = library() / "cache";
  std::filesystem::remove_all(cache);
  std::filesystem::remove_all(library() / "data/Kept");  // what a run before this one left
  const std::string dial = R"({"modifier_library": [{"id": "Wide-0x3", "name": "Wide", "channel": {"id": "value", "value": 0.25},
      "formulas": [{"output": "Figure:#Other?value", "operations": [{"op": "push", "url": "Figure:#Wide-0x3?value"}, {"op": "push", "val": 2}, {"op": "mult"}]}],
      "morph": {"vertex_count": 4, "hd_url": "/data/Figure/HD/Wide.dhdm", "deltas": {"count": 1, "values": [[1, 1, 0, 0]]}}}]})";
  write("data/Kept/Morphs/Wide.dsf", dial);
  const auto first = indexMorphs(*std::make_unique<AssetStore>(Library({library()}), cache), "data/Kept/Morphs");
  ASSERT_EQ(first->dials.size(), 1u);
  ASSERT_FALSE(std::filesystem::is_empty(cache));

  // the file's bytes changed but not its size or time: the next run's store takes the cache's
  const std::filesystem::path file    = library() / "data/Kept/Morphs/Wide.dsf";
  const auto                  written = std::filesystem::last_write_time(file);
  std::string                 renamed = dial;
  renamed.replace(renamed.find("\"Wide\""), 6, "\"Thin\"");
  write("data/Kept/Morphs/Wide.dsf", renamed);
  std::filesystem::last_write_time(file, written);
  const auto kept = indexMorphs(*std::make_unique<AssetStore>(Library({library()}), cache), "data/Kept/Morphs");
  ASSERT_EQ(kept->dials.size(), 1u);
  const fv::daz::MorphDial& wide = kept->dials[0];
  EXPECT_EQ(wide.name, "Wide");
  EXPECT_EQ(wide.id, "Wide-0x3");
  EXPECT_EQ(wide.file, "data/Kept/Morphs/Wide.dsf");
  EXPECT_EQ(wide.value, 0.25f);
  EXPECT_EQ(wide.vertexCount, 4u);
  EXPECT_EQ(wide.hdFile, "data/Figure/HD/Wide.dhdm");
  ASSERT_EQ(kept->formulas.size(), first->formulas.size());
  EXPECT_EQ(kept->formulas[0].output, first->formulas[0].output);
  EXPECT_EQ(kept->formulas[0].steps.size(), first->formulas[0].steps.size());

  // a new time is a changed file: read again; and a file added is read with it
  std::filesystem::last_write_time(file, written + std::chrono::seconds(2));
  write("data/Kept/Morphs/Tall.dsf", R"({"modifier_library": [{"id": "Tall", "name": "Tall", "channel": {"id": "value", "value": 0}}]})");
  const auto changed = indexMorphs(*std::make_unique<AssetStore>(Library({library()}), cache), "data/Kept/Morphs");
  ASSERT_EQ(changed->dials.size(), 2u);
  EXPECT_TRUE(changed->find("Thin"));
  EXPECT_TRUE(changed->find("Tall"));

  // a file that can't be read is tried again each run, as it may have failed only then, but isn't
  // kept, so the cache isn't written again for it
  std::filesystem::path index;
  for(const auto& entry : std::filesystem::directory_iterator(cache))
    if(entry.path().filename().string().starts_with("morphs-"))
      index = entry.path();
  ASSERT_FALSE(index.empty());
  const auto before = std::filesystem::last_write_time(index) - std::chrono::hours(1);
  std::filesystem::last_write_time(index, before);
  write("data/Kept/Morphs/Broken.dsf", "{not a file");
  for(int run = 0; run < 2; ++run) {
    const auto broken = indexMorphs(*std::make_unique<AssetStore>(Library({library()}), cache), "data/Kept/Morphs");
    EXPECT_EQ(broken->dials.size(), 2u);
    EXPECT_EQ(broken->unread, changed->unread + 1);
  }
  EXPECT_EQ(std::filesystem::last_write_time(index), before);

  // a store with no cache folder reads the files as they are
  EXPECT_TRUE(indexMorphs(*std::make_unique<AssetStore>(Library({library()})), "data/Kept/Morphs")->find("Thin"));
}
