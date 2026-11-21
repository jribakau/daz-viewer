#include "engine/io/image_decode.hpp"
#include "engine/io/tiff.hpp"

#include <gtest/gtest.h>

#include <zlib.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>

using fv::io::decodeTiff;

namespace {
struct Field {
  uint16_t              tag  = 0;
  uint16_t              type = 3;  // SHORT; 4 for LONG
  std::vector<uint32_t> values;
};

// A TIFF of one image: its header, its strips, then its directory (the strips' offsets and sizes added)
// and the values too long to stand in it, in either byte order
std::vector<std::byte> tiff(std::vector<Field> fields, const std::vector<std::vector<uint8_t>>& strips, bool big = false) {
  std::vector<std::byte> out;
  const auto             put = [&](uint64_t value, size_t size, size_t at) {
    for(size_t k = 0; k < size; ++k)
      out[at + k] = std::byte(big ? value >> (8 * (size - 1 - k)) : value >> (8 * k));
  };
  const auto append = [&](uint64_t value, size_t size) {
    out.resize(out.size() + size);
    put(value, size, out.size() - size);
  };
  out.push_back(std::byte(big ? 'M' : 'I'));
  out.push_back(std::byte(big ? 'M' : 'I'));
  append(42, 2);
  append(0, 4);  // the directory's offset, written once it is known
  Field offsets{.tag = 273, .type = 4}, counts{.tag = 279, .type = 4};
  for(const auto& strip : strips) {
    offsets.values.push_back(uint32_t(out.size()));
    counts.values.push_back(uint32_t(strip.size()));
    for(const uint8_t b : strip)
      out.push_back(std::byte(b));
  }
  fields.push_back(offsets);
  fields.push_back(counts);
  std::ranges::sort(fields, {}, &Field::tag);
  put(out.size(), 4, 4);
  const size_t directory = out.size();
  append(fields.size(), 2);
  out.resize(out.size() + fields.size() * 12 + 4);
  for(size_t i = 0; i < fields.size(); ++i) {
    const Field& f     = fields[i];
    const size_t entry = directory + 2 + i * 12, size = f.type == 4 ? 4 : 2;
    put(f.tag, 2, entry);
    put(f.type, 2, entry + 2);
    put(f.values.size(), 4, entry + 4);
    size_t at = entry + 8;
    if(size * f.values.size() > 4) {
      put(out.size(), 4, entry + 8);
      at = out.size();
      out.resize(out.size() + size * f.values.size());
    }
    for(size_t k = 0; k < f.values.size(); ++k)
      put(f.values[k], size, at + k * size);
  }
  return out;
}

// LZW codes of 9 bits, most significant bit first
std::vector<uint8_t> lzw(std::initializer_list<uint32_t> codes) {
  std::vector<uint8_t> out;
  uint64_t             held = 0;
  int                  bits = 0;
  for(const uint32_t code : codes) {
    held = held << 9 | code;
    bits += 9;
    while(bits >= 8) {
      out.push_back(uint8_t(held >> (bits - 8)));
      bits -= 8;
    }
  }
  if(bits > 0)
    out.push_back(uint8_t(held << (8 - bits)));
  return out;
}

std::vector<uint8_t> pixel(const fv::io::Rgba8Pixels& image, size_t i) {
  return {uint8_t(image.pixels[i * 4]), uint8_t(image.pixels[i * 4 + 1]), uint8_t(image.pixels[i * 4 + 2]),
          uint8_t(image.pixels[i * 4 + 3])};
}

std::vector<uint8_t> deflated(const std::vector<uint8_t>& raw) {
  uLongf               size = compressBound(uLong(raw.size()));
  std::vector<uint8_t> out(size);
  EXPECT_EQ(compress(out.data(), &size, raw.data(), uLong(raw.size())), Z_OK);
  out.resize(size);
  return out;
}
}  // namespace

TEST(Tiff, AnUncompressedRgbImageIsReadAsItsPixelsOpaque) {
  const auto file = tiff({{256, 3, {2}}, {257, 3, {2}}, {258, 3, {8, 8, 8}}, {262, 3, {2}}, {277, 3, {3}}, {278, 3, {1}}},
                         {{255, 0, 0, 0, 255, 0}, {0, 0, 255, 10, 20, 30}});
  EXPECT_TRUE(fv::io::isTiff(file));
  const auto image = decodeTiff(file);
  ASSERT_TRUE(image) << image.error();
  ASSERT_EQ(image->width, 2u);
  ASSERT_EQ(image->height, 2u);
  EXPECT_EQ(pixel(*image, 0), (std::vector<uint8_t>{255, 0, 0, 255}));
  EXPECT_EQ(pixel(*image, 3), (std::vector<uint8_t>{10, 20, 30, 255}));
}

TEST(Tiff, ABigEndianSixteenBitGreyWithAlphaTakesItsHighBytes) {
  const auto file =
      tiff({{256, 3, {1}}, {257, 3, {1}}, {258, 3, {16, 16}}, {262, 3, {1}}, {277, 3, {2}}}, {{0x12, 0x34, 0x80, 0x00}}, true);
  const auto image = decodeTiff(file);
  ASSERT_TRUE(image) << image.error();
  EXPECT_EQ(pixel(*image, 0), (std::vector<uint8_t>{0x12, 0x12, 0x12, 0x80}));
}

TEST(Tiff, LzwIsReadAsTiffWritesItAndThePredictorUndone) {
  // "aaa": a, then the code that a and a make, read before it is made
  const auto grey =
      decodeTiff(tiff({{256, 3, {3}}, {257, 3, {1}}, {258, 3, {8}}, {259, 3, {5}}, {262, 3, {1}}}, {lzw({256, 97, 258, 257})}));
  ASSERT_TRUE(grey) << grey.error();
  for(size_t i = 0; i < 3; ++i)
    EXPECT_EQ(pixel(*grey, i), (std::vector<uint8_t>{97, 97, 97, 255}));
  // two RGB pixels, the second stored as its difference from the first
  const auto rgb = decodeTiff(
      tiff({{256, 3, {2}}, {257, 3, {1}}, {258, 3, {8, 8, 8}}, {259, 3, {5}}, {262, 3, {2}}, {277, 3, {3}}, {317, 3, {2}}},
           {lzw({256, 10, 20, 30, 5, 5, 5, 257})}));
  ASSERT_TRUE(rgb) << rgb.error();
  EXPECT_EQ(pixel(*rgb, 1), (std::vector<uint8_t>{15, 25, 35, 255}));
}

TEST(Tiff, DeflateAndPackBitsAreRead) {
  const std::vector<uint8_t> raw = {0x10, 0xFF, 0x20, 0xFF, 0x30, 0xFF};  // one 16-bit RGB pixel, little-endian
  const auto                 deep =
      decodeTiff(tiff({{256, 3, {1}}, {257, 3, {1}}, {258, 3, {16, 16, 16}}, {259, 3, {8}}, {262, 3, {2}}, {277, 3, {3}}},
                      {deflated(raw)}));
  ASSERT_TRUE(deep) << deep.error();
  EXPECT_EQ(pixel(*deep, 0), (std::vector<uint8_t>{0xFF, 0xFF, 0xFF, 255}));
  // four greys: 7 repeated four times
  const auto packed =
      decodeTiff(tiff({{256, 3, {4}}, {257, 3, {1}}, {258, 3, {8}}, {259, 4, {32773}}, {262, 3, {1}}}, {{0xFD, 7}}));
  ASSERT_TRUE(packed) << packed.error();
  EXPECT_EQ(pixel(*packed, 3), (std::vector<uint8_t>{7, 7, 7, 255}));
}

TEST(Tiff, WhatIsntReadSaysWhy) {
  const auto jpeg =
      decodeTiff(tiff({{256, 3, {1}}, {257, 3, {1}}, {258, 3, {8, 8, 8}}, {259, 3, {7}}, {262, 3, {2}}, {277, 3, {3}}}, {{0}}));
  ASSERT_FALSE(jpeg);
  EXPECT_NE(jpeg.error().find("compression"), std::string::npos) << jpeg.error();
  const std::vector<std::byte> notOne(16, std::byte(0));
  EXPECT_FALSE(fv::io::isTiff(notOne));
  // a strip that ends early
  EXPECT_FALSE(decodeTiff(tiff({{256, 3, {4}}, {257, 3, {1}}, {258, 3, {8}}, {262, 3, {1}}}, {{1, 2}})));
}

TEST(Tiff, ATileLargerThanAnImageMayBeIsDamage) {
  // one float RGBA pixel in a tile of 2^31 by 2^31, whose bytes (2^66) a size can't hold, and one of
  // 2^16 by 2^16 it could; both say so rather than read past the tile or ask for more than an image has
  const auto tiled = [](uint32_t side, uint32_t bytes) {
    return tiff({{256, 3, {1}},
                 {257, 3, {1}},
                 {258, 3, {32, 32, 32, 32}},
                 {262, 3, {2}},
                 {277, 3, {4}},
                 {322, 4, {side}},
                 {323, 4, {side}},
                 {324, 4, {8}},
                 {325, 4, {bytes}},
                 {339, 3, {3, 3, 3, 3}}},
                {std::vector<uint8_t>(bytes, 0)});
  };
  for(const uint32_t side : {uint32_t(1) << 31, uint32_t(1) << 16}) {
    const auto image = decodeTiff(tiled(side, 16));
    ASSERT_FALSE(image) << side;
    EXPECT_NE(image.error().find("tiles"), std::string::npos) << image.error();
  }
  // a whole tile reaching past a small image is read
  const auto small = decodeTiff(tiled(16, 16 * 16 * 16));
  ASSERT_TRUE(small) << small.error();
  EXPECT_EQ(small->width, 1u);
}

TEST(Tiff, TheImporterDecodesATiffWithItsLevels) {
  const auto file    = tiff({{256, 3, {2}}, {257, 3, {2}}, {258, 3, {8, 8, 8}}, {262, 3, {2}}, {277, 3, {3}}},
                            {std::vector<uint8_t>(12, 200)});
  const auto decoded = fv::io::decodeImage(file, true);
  ASSERT_TRUE(decoded.ok()) << decoded.error;
  EXPECT_EQ(decoded.image.width, 2u);
  EXPECT_EQ(decoded.image.levels.size(), 2u);
}

// With FV_DAZ_LIBRARY naming a content folder: every TIFF in it is read, but JPEG-compressed ones
TEST(Tiff, EveryTiffOfARealLibraryIsReadButJpegOnes) {
  char*  variable = nullptr;
  size_t length   = 0;
  if(_dupenv_s(&variable, &length, "FV_DAZ_LIBRARY") != 0 || !variable)
    GTEST_SKIP() << "FV_DAZ_LIBRARY names no content folder";
  const std::filesystem::path root(std::u8string(reinterpret_cast<const char8_t*>(variable)));
  std::free(variable);
  size_t read = 0, jpeg = 0;
  for(const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
    std::string extension = entry.path().extension().string();
    std::ranges::transform(extension, extension.begin(),
                           [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
    if(extension != ".tif" && extension != ".tiff")
      continue;
    std::ifstream     in(entry.path(), std::ios::binary);
    std::vector<char> text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto        bytes = std::as_bytes(std::span(text));
    const auto        image = decodeTiff(bytes);
    if(image)
      ++read;
    else if(image.error().find("compression (7)") != std::string::npos)
      ++jpeg;
    else
      ADD_FAILURE() << entry.path().filename().string() << ": " << image.error();
  }
  std::printf("%zu TIFFs read, %zu JPEG-compressed ones not\n", read, jpeg);
}
