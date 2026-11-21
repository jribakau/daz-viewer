#include "engine/daz/dson.hpp"

#include <gtest/gtest.h>
#include <zlib.h>

#include <string>
#include <vector>

using fv::daz::DsonFile;
using fv::daz::Element;

namespace {
std::span<const std::byte> bytesOf(const std::string& text) {
  return {reinterpret_cast<const std::byte*>(text.data()), text.size()};
}

// `text` gzipped, as DAZ Studio saves a compressed file
std::vector<std::byte> gzipped(const std::string& text) {
  constexpr int kGzipWindow = 15 + 16;
  constexpr int kMemLevel   = 8;
  z_stream      stream{};
  EXPECT_EQ(deflateInit2(&stream, Z_BEST_COMPRESSION, Z_DEFLATED, kGzipWindow, kMemLevel, Z_DEFAULT_STRATEGY), Z_OK);
  std::vector<std::byte> out(deflateBound(&stream, uLong(text.size())));
  stream.next_in   = reinterpret_cast<Bytef*>(const_cast<char*>(text.data()));
  stream.avail_in  = uInt(text.size());
  stream.next_out  = reinterpret_cast<Bytef*>(out.data());
  stream.avail_out = uInt(out.size());
  EXPECT_EQ(deflate(&stream, Z_FINISH), Z_STREAM_END);
  out.resize(stream.total_out);
  deflateEnd(&stream);
  return out;
}

// A figure's file, cut down: a node, a geometry with its table of vertices, and a node of the same
// id as the geometry, which a reference into node_library must find instead
const std::string kFigure = R"({"file_version": "0.6.0.0", "asset_info": {"id": "/data/x.dsf"},
  "geometry_library": [{"id": "body", "vertices": {"count": 3, "values": [[0, 0, 0], [1.5, 0, 0], [0, 2, -1]]}}],
  "node_library": [{"id": "body", "name": "first"}, {"id": "hip", "type": "bone"}, {"id": "body", "name": "second"}]})";
}  // namespace

TEST(Dson, AFileIsParsedAndItsLibrariesEntriesFoundById) {
  const auto file = DsonFile::parse(bytesOf(kFigure), "data/x.dsf");
  ASSERT_TRUE(file) << file.error();
  EXPECT_EQ((*file)->name(), "data/x.dsf");
  const auto bone = (*file)->entry("hip");
  ASSERT_TRUE(bone);
  EXPECT_EQ(fv::daz::textOf(*bone, "type"), "bone");
  // in the library asked for, the first of its id
  const auto node = (*file)->entry("body", "node_library");
  ASSERT_TRUE(node);
  EXPECT_EQ(fv::daz::textOf(*node, "name"), "first");
  EXPECT_TRUE((*file)->entry("body", "geometry_library"));
  EXPECT_FALSE((*file)->entry("nothing"));
  EXPECT_FALSE((*file)->entry("hip", "geometry_library"));
}

TEST(Dson, ItsKeysKeepTheFilesOrder) {
  const auto file = DsonFile::parse(bytesOf(kFigure), "data/x.dsf");
  ASSERT_TRUE(file);
  std::vector<std::string_view> keys;
  for(const auto field : (*file)->root().get_object().value_unsafe())
    keys.push_back(field.key);
  EXPECT_EQ(keys, (std::vector<std::string_view>{"file_version", "asset_info", "geometry_library", "node_library"}));
}

TEST(Dson, AGzippedFileIsReadAsItsText) {
  const auto file = DsonFile::parse(gzipped(kFigure), "data/x.dsf");
  ASSERT_TRUE(file) << file.error();
  EXPECT_TRUE((*file)->entry("hip"));

  std::vector<std::byte> damaged = gzipped(kFigure);
  damaged.resize(damaged.size() / 2);
  const auto cut = DsonFile::parse(damaged, "data/cut.dsf");
  ASSERT_FALSE(cut);
  EXPECT_NE(cut.error().find("data/cut.dsf"), std::string::npos) << cut.error();
}

TEST(Dson, ATablesRowsAreReadAsNumbers) {
  const auto file = DsonFile::parse(bytesOf(kFigure), "data/x.dsf");
  ASSERT_TRUE(file);
  const auto geometry = (*file)->entry("body", "geometry_library");
  ASSERT_TRUE(geometry);
  std::vector<std::vector<double>> rows;
  const Element                    vertices = *fv::daz::member(*geometry, "vertices");
  ASSERT_TRUE(fv::daz::eachRow(*fv::daz::member(vertices, "values"),
                               [&](std::span<const double> row) { rows.emplace_back(row.begin(), row.end()); }));
  ASSERT_EQ(rows.size(), 3u);
  EXPECT_EQ(rows[1], (std::vector<double>{1.5, 0, 0}));  // whole numbers and not alike
  EXPECT_EQ(rows[2], (std::vector<double>{0, 2, -1}));
  EXPECT_EQ(fv::daz::numberOf(vertices, "count"), 3.0);
  EXPECT_FALSE(fv::daz::eachRow(*fv::daz::member(*geometry, "id"), [](std::span<const double>) {}));
}

TEST(Dson, WhatIsntJsonIsRefusedWithItsName) {
  const auto file = DsonFile::parse(bytesOf("{\"cut\": [1, 2"), "data/broken.duf");
  ASSERT_FALSE(file);
  EXPECT_NE(file.error().find("data/broken.duf"), std::string::npos) << file.error();
}
