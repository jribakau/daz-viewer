#include "engine/daz/library.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>

using fv::daz::AssetRef;
using fv::daz::AssetStore;
using fv::daz::Library;
using fv::daz::parseRef;

namespace {
// Two content folders, as DAZ Studio has its own and the user's; `file` written into the second
std::filesystem::path folder(const char* name) {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_daz_library" / name;
  std::filesystem::create_directories(path);
  return path;
}
void write(const std::filesystem::path& root, const std::string& file, const std::string& text) {
  const std::filesystem::path path = root / std::filesystem::path(std::u8string(file.begin(), file.end()));
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}
}  // namespace

TEST(DazLibrary, AUriIsAFileInTheLibraryAndAnEntryInIt) {
  EXPECT_EQ(parseRef("/data/Daz%203D/Genesis%209/Base/Genesis9.dsf#Genesis9", "x.duf"),
            (AssetRef{.file = "data/Daz 3D/Genesis 9/Base/Genesis9.dsf", .id = "Genesis9"}));
  EXPECT_EQ(parseRef("#l_shin%20bend", "data/a.dsf"), (AssetRef{.file = "data/a.dsf", .id = "l_shin bend"}));
  EXPECT_EQ(parseRef("/data/a.dsf", "x.duf"), (AssetRef{.file = "data/a.dsf", .id = ""}));
  EXPECT_EQ(parseRef("/data/a.dsf#Genesis9:?value", "x.duf"), (AssetRef{.file = "data/a.dsf", .id = "Genesis9:"}));
  EXPECT_FALSE(parseRef("name://@selection", "x.duf"));
  EXPECT_FALSE(parseRef("", "x.duf"));
  EXPECT_EQ(fv::daz::decodeUri("Leyla%209"), "Leyla 9");
  EXPECT_EQ(fv::daz::decodeUri("100%"), "100%");  // broken: as it is
}

TEST(DazLibrary, AFileIsFoundInTheFirstFolderThatHasItAndNeverOutsideThem) {
  const std::filesystem::path first = folder("first"), second = folder("second");
  write(second, "data/Genèse/x.dsf", "{}");
  const Library library({first, second});
  EXPECT_EQ(library.find("data/Genèse/x.dsf"), second / std::filesystem::path(u8"data/Genèse/x.dsf"));
  EXPECT_FALSE(library.find("data/missing.dsf"));
  EXPECT_FALSE(library.find("../first/data/Genèse/x.dsf"));
  EXPECT_FALSE(library.find((second / "data" / "x.dsf").string()));
}

// A file on disk is placed in the library's folder that holds it, else in a content folder of its own
// above it (one with a data folder: another library, as the old app's libraryFor found it)
TEST(DazLibrary, AFileOnDiskIsPlacedInTheFolderOfLibraryThatHoldsIt) {
  const std::filesystem::path ours = folder("ours"), theirs = folder("theirs"), loose = folder("loose");
  write(ours, "People/Genesis 9/Poses/Wave.duf", "{}");
  write(theirs, "data/x.dsf", "{}");
  write(theirs, "People/Genesis 9/Poses/Product/Sit.duf", "{}");
  write(loose, "Sit.duf", "{}");
  const Library library({ours});
  EXPECT_EQ(library.placeOf(ours / "People" / "Genesis 9" / "Poses" / "Wave.duf"),
            (fv::daz::LibraryPlace{.root = ours, .path = "People/Genesis 9/Poses/Wave.duf", .ours = true}));
  const auto place = library.placeOf(theirs / "People" / "Genesis 9" / "Poses" / "Product" / "Sit.duf");
  ASSERT_TRUE(place);
  EXPECT_EQ(place->path, "People/Genesis 9/Poses/Product/Sit.duf");
  EXPECT_FALSE(place->ours);
  EXPECT_TRUE(std::filesystem::equivalent(place->root, theirs));
  // nothing above it holds a data folder: none (unless one of the temporary folder's parents does)
  bool above = false;
  for(std::filesystem::path up = loose; !up.empty() && up != up.root_path(); up = up.parent_path())
    above = above || std::filesystem::is_directory(up / "data");
  if(!above)
    EXPECT_FALSE(library.placeOf(loose / "Sit.duf"));
}

TEST(DazLibrary, AFileIsParsedOnceAndAReferenceFindsItsEntry) {
  const std::filesystem::path root = folder("store");
  write(root, "data/Figure/figure.dsf", R"({"node_library": [{"id": "hip", "type": "bone"}]})");
  AssetStore store(Library({root}));
  const auto first = store.file("data/Figure/figure.dsf");
  ASSERT_TRUE(first) << first.error();
  const auto again = store.file("data/figure/FIGURE.dsf");  // Windows' folders don't tell case apart
  ASSERT_TRUE(again);
  EXPECT_EQ(first->get(), again->get());

  const auto hip = store.resolve(*parseRef("/data/Figure/figure.dsf#hip", ""), "node_library");
  ASSERT_TRUE(hip) << hip.error();
  EXPECT_EQ(fv::daz::textOf(hip->entry, "type"), "bone");

  const auto missing = store.resolve(*parseRef("/data/Figure/gone.dsf#hip", ""));
  ASSERT_FALSE(missing);
  EXPECT_NE(missing.error().find("gone.dsf"), std::string::npos) << missing.error();
  const auto noEntry = store.resolve(*parseRef("/data/Figure/figure.dsf#knee", ""));
  ASSERT_FALSE(noEntry);
  EXPECT_NE(noEntry.error().find("knee"), std::string::npos) << noEntry.error();
}

TEST(DazLibrary, FilesAreSharedWhileALoadUsesTheStoreAndLetGoAfterTheLast) {
  const std::filesystem::path root = folder("in use");
  write(root, "data/a.dsf", R"({"node_library": [{"id": "a"}]})");
  std::filesystem::remove(root / "data/b.dsf");  // what a run before this one wrote
  AssetStore                             store(Library({root}));
  std::weak_ptr<const fv::daz::DsonFile> read;
  {
    const AssetStore::InUse one(store);
    {
      const AssetStore::InUse two(store);  // another load beside it
      const auto              first = store.file("data/a.dsf");
      ASSERT_TRUE(first);
      read = *first;
    }
    // the other load still uses it: kept, and shared
    ASSERT_FALSE(read.expired());
    const auto again = store.file("data/a.dsf");
    ASSERT_TRUE(again);
    EXPECT_EQ(again->get(), read.lock().get());
  }
  EXPECT_TRUE(read.expired());  // no load uses it: let go

  // and a file that failed is tried again once no load uses the store, as it may be there now
  {
    const AssetStore::InUse use(store);
    EXPECT_FALSE(store.file("data/b.dsf"));
  }
  write(root, "data/b.dsf", R"({"node_library": [{"id": "b"}]})");
  const AssetStore::InUse use(store);
  EXPECT_TRUE(store.file("data/b.dsf"));
}

// With FV_DAZ_LIBRARY naming a content folder: a character's file and the figure it is made on, read
// from it as they are, and how long they take
TEST(DazLibrary, ACharacterAndItsFigureAreReadFromARealLibrary) {
  char*  variable = nullptr;
  size_t length   = 0;
  if(_dupenv_s(&variable, &length, "FV_DAZ_LIBRARY") != 0 || !variable)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  const std::u8string root(reinterpret_cast<const char8_t*>(variable));
  std::free(variable);
  AssetStore store(Library({std::filesystem::path(root)}));
  const auto started   = std::chrono::steady_clock::now();
  const auto character = store.file("People/Genesis 9/Characters/Leyla 9.duf");
  ASSERT_TRUE(character) << character.error();
  const auto read = std::chrono::steady_clock::now();
  const auto figure = store.resolve(*parseRef("/data/Daz%203D/Genesis%209/Base/Genesis9.dsf#Genesis9", ""), "node_library");
  ASSERT_TRUE(figure) << figure.error();
  const auto done = std::chrono::steady_clock::now();
  using Ms        = std::chrono::duration<double, std::milli>;
  std::printf("Leyla 9.duf in %.0f ms, Genesis9.dsf in %.0f ms\n", Ms(read - started).count(), Ms(done - read).count());
  EXPECT_EQ(fv::daz::textOf(figure->entry, "type"), "figure");
}
