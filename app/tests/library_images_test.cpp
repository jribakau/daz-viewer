#include "app/library_images.hpp"

#include <gtest/gtest.h>

#include <fstream>

namespace {
// How a PNG begins: what tells a picture from another file
constexpr char kPngHead[] = "\x89PNG\r\n\x1a\n";

void writePicture(const std::filesystem::path& path, const std::string& body) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << kPngHead << body;
}
}  // namespace

TEST(LibraryImages, AnImageInTheLibraryIsNamedWhereItIsAnyOtherCopiedIntoIt) {
  const std::filesystem::path folder  = std::filesystem::path(testing::TempDir()) / "fv_library_images";
  const std::filesystem::path library = folder / "library";
  std::filesystem::remove_all(folder);
  writePicture(library / "Runtime" / "Textures" / "skin.png", "a");
  writePicture(library / "Runtime" / "Textures" / "My Shop" / "100%.png", "b");
  writePicture(folder / "elsewhere" / "My Print (2).png", "picture");
  writePicture(folder / "elsewhere" / "fabric.webp", "webp");
  std::ofstream(folder / "elsewhere" / "notes.png", std::ios::binary) << "text, named as a picture";
  const std::vector<std::filesystem::path> roots = {library};

  EXPECT_EQ(fv::app::libraryImage(library / "Runtime" / "Textures" / "skin.png", roots), "/Runtime/Textures/skin.png");
  // named as DSON writes paths, as the old app did: what decodeUri would misread encoded
  EXPECT_EQ(fv::app::libraryImage(library / "Runtime" / "Textures" / "My Shop" / "100%.png", roots),
            "/Runtime/Textures/My%20Shop/100%25.png");
  const auto copied = fv::app::libraryImage(folder / "elsewhere" / "My Print (2).png", roots);
  ASSERT_TRUE(copied) << copied.error();
  EXPECT_TRUE(copied->starts_with("/Runtime/Textures/FigureViewer/User/"));
  EXPECT_TRUE(copied->ends_with("/My_Print__2_.png"));
  EXPECT_TRUE(std::filesystem::is_regular_file(library / copied->substr(1)));
  EXPECT_EQ(fv::app::libraryImage(folder / "elsewhere" / "My Print (2).png", roots), copied);  // once
  // what the engine can't decode is refused: by its extension, or by how it begins
  EXPECT_FALSE(fv::app::libraryImage(folder / "elsewhere" / "fabric.webp", roots));
  EXPECT_FALSE(fv::app::libraryImage(folder / "elsewhere" / "notes.png", roots));
  EXPECT_FALSE(fv::app::libraryImage(folder / "elsewhere" / "gone.png", roots));
}

TEST(LibraryImages, AFileAFolderBeforeHidesIsCopied) {
  const std::filesystem::path folder = std::filesystem::path(testing::TempDir()) / "fv_library_images_shadowed";
  std::filesystem::remove_all(folder);
  writePicture(folder / "first" / "Runtime" / "Textures" / "skin.png", "first's");
  writePicture(folder / "second" / "Runtime" / "Textures" / "skin.png", "second's");
  const std::vector<std::filesystem::path> roots = {folder / "first", folder / "second"};
  // the library would find the first folder's for that path: the second's is copied instead
  const auto rel = fv::app::libraryImage(folder / "second" / "Runtime" / "Textures" / "skin.png", roots);
  ASSERT_TRUE(rel) << rel.error();
  EXPECT_TRUE(rel->starts_with("/Runtime/Textures/FigureViewer/User/"));
  EXPECT_EQ(fv::app::libraryImage(folder / "first" / "Runtime" / "Textures" / "skin.png", roots), "/Runtime/Textures/skin.png");
}

TEST(LibraryImages, ANameKeepsPlainCharactersEachOtherOneUnderscore) {
  EXPECT_EQ(fv::app::sanitisedName("a b/ç?.PNG"), "a_b___.PNG");  // the old app's own case
  EXPECT_EQ(fv::app::sanitisedName("x-1_y.2.tga"), "x-1_y.2.tga");
  EXPECT_EQ(fv::app::sanitisedName("Tissu_ç.png"), "Tissu__.png");
  EXPECT_EQ(fv::app::encodedRel("Runtime/a b#1?.png"), "Runtime/a%20b%231%3F.png");
}
