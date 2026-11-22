#include "engine/daz/disk_cache.hpp"

#include <gtest/gtest.h>

#include <fstream>

using fv::daz::CacheReader;
using fv::daz::CacheWriter;

TEST(DazDiskCache, ValuesComeBackAsTheyWereWrittenForTheirKeyAndVersion) {
  CacheWriter out(3, "morphs:data/x");
  out.put(uint32_t(7));
  out.put(std::string_view("a dial"));
  out.putAll(std::span<const float>(std::vector{1.5f, 2.5f}));
  const std::vector<std::byte> bytes(out.bytes().begin(), out.bytes().end());

  CacheReader        in(bytes, 3, "morphs:data/x");
  uint32_t           number = 0;
  std::string        text;
  std::vector<float> values;
  ASSERT_TRUE(in.ok());
  EXPECT_TRUE(in.get(number) && in.get(text) && in.getAll(values, 2));
  EXPECT_EQ(number, 7u);
  EXPECT_EQ(text, "a dial");
  EXPECT_EQ(values, (std::vector{1.5f, 2.5f}));
  EXPECT_TRUE(in.done());

  // another version's, another key's, an array longer than asked, a file cut short: refused
  EXPECT_FALSE(CacheReader(bytes, 4, "morphs:data/x").ok());
  EXPECT_FALSE(CacheReader(bytes, 3, "morphs:data/y").ok());
  CacheReader longer(bytes, 3, "morphs:data/x");
  EXPECT_FALSE(longer.get(number) && longer.get(text) && longer.getAll(values, 1));
  CacheReader cut(std::span(bytes).first(bytes.size() - 1), 3, "morphs:data/x");
  EXPECT_FALSE(cut.get(number) && cut.get(text) && cut.getAll(values, 2));
  CacheReader unfinished(bytes, 3, "morphs:data/x");
  EXPECT_TRUE(unfinished.get(number));
  EXPECT_FALSE(unfinished.done());
}

TEST(DazDiskCache, AFileIsWrittenWholeIntoAFolderMadeForItAndReadBack) {
  const std::filesystem::path folder = std::filesystem::path(testing::TempDir()) / "fv_daz_cache" / "made";
  std::filesystem::remove_all(folder.parent_path());
  const std::filesystem::path file = fv::daz::cacheFile(folder, "fit", "bound:a|b");
  EXPECT_EQ(file, fv::daz::cacheFile(folder, "fit", "bound:a|b"));  // the same name every run
  EXPECT_NE(file, fv::daz::cacheFile(folder, "fit", "bound:a|c"));
  EXPECT_FALSE(fv::daz::readCache(file));
  const std::vector<std::byte> bytes = {std::byte(1), std::byte(2), std::byte(3)};
  ASSERT_TRUE(fv::daz::writeCache(file, bytes));
  EXPECT_EQ(fv::daz::readCache(file), bytes);
  ASSERT_TRUE(fv::daz::writeCache(file, std::span(bytes).first(1)));  // over the one there
  EXPECT_EQ(fv::daz::readCache(file)->size(), 1u);
  EXPECT_EQ(std::distance(std::filesystem::directory_iterator(folder), {}), 1);  // no temporary left beside it

  const auto stamp = fv::daz::stampOf(file);
  ASSERT_TRUE(stamp);
  EXPECT_EQ(stamp->size, 1u);
  EXPECT_EQ(stamp, fv::daz::stampOf(std::filesystem::directory_entry(file)));
  EXPECT_FALSE(fv::daz::stampOf(folder / "missing.bin"));
}

TEST(DazDiskCache, ACacheFileIsOneItNamesOrWritesThroughAndNothingElse) {
  const std::filesystem::path folder = std::filesystem::path(testing::TempDir()) / "fv_daz_cache" / "named";
  const std::filesystem::path file   = fv::daz::cacheFile(folder, "morphs", "data/x");
  EXPECT_TRUE(fv::daz::isCacheFile(file));
  EXPECT_TRUE(fv::daz::isCacheFile(fv::daz::cacheFile(folder, "library", "roots")));
  std::filesystem::path writing = file;
  writing += ".1234-7.tmp";  // writeCache's on its way
  EXPECT_TRUE(fv::daz::isCacheFile(writing));
  // what else a folder the user chose holds
  for(const char* other : {"notes.txt", "fit-01c8.bin", "fit-01c81c5620d485c3.bin.bak", "Fit-01c81c5620d485c3.bin", "photo.jpg", ""})
    EXPECT_FALSE(fv::daz::isCacheFile(folder / other)) << other;
}
