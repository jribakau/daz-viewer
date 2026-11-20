#include "engine/core/mapped_file.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <string_view>

using fv::core::MappedFile;

namespace {

std::filesystem::path testFile(const std::string& name, std::string_view contents)
{
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / ("fv_mapped_file_" + name);
  std::ofstream(path, std::ios::binary).write(contents.data(), std::streamsize(contents.size()));
  return path;
}

std::string_view text(const MappedFile& file)
{
  return {reinterpret_cast<const char*>(file.bytes().data()), file.bytes().size()};
}

}  // namespace

TEST(MappedFile, ReadsWhatTheFileHolds)
{
  const MappedFile file = MappedFile::open(testFile("hello", "hello, mapping"));
  ASSERT_TRUE(file.ok()) << file.error();
  EXPECT_EQ(text(file), "hello, mapping");
}

TEST(MappedFile, AnEmptyFileIsEmptyNotAnError)
{
  const MappedFile file = MappedFile::open(testFile("empty", ""));
  EXPECT_TRUE(file.ok()) << file.error();
  EXPECT_TRUE(file.bytes().empty());
}

TEST(MappedFile, AMissingFileIsAnErrorThatNamesIt)
{
  const MappedFile file = MappedFile::open(std::filesystem::path(testing::TempDir()) / "fv_mapped_file_nothing.bin");
  EXPECT_FALSE(file.ok());
  EXPECT_TRUE(file.bytes().empty());
  EXPECT_NE(file.error().find("fv_mapped_file_nothing.bin"), std::string::npos) << file.error();
}

TEST(MappedFile, MovingHandsTheMappingOver)
{
  MappedFile first = MappedFile::open(testFile("moved", "moved bytes"));
  MappedFile second;
  second = std::move(first);
  EXPECT_TRUE(first.bytes().empty());
  EXPECT_EQ(text(second), "moved bytes");
}
