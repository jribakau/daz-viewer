#include "engine/io/image_decode.hpp"

#include <gtest/gtest.h>
#include <nvimageformats/nv_ktx.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <cstdint>
#include <cstring>
#include <sstream>
#include <vector>

using fv::io::decodeImage;

namespace {
// `pixels` (RGBA8, w x h) as a PNG file's bytes
std::vector<std::byte> png(const std::vector<uint8_t>& pixels, int w, int h) {
  std::vector<std::byte> out;
  stbi_write_png_to_func(
      [](void* context, void* data, int size) {
        auto* bytes = static_cast<std::vector<std::byte>*>(context);
        bytes->insert(bytes->end(), static_cast<std::byte*>(data), static_cast<std::byte*>(data) + size);
      },
      &out, w, h, 4, pixels.data(), w * 4);
  return out;
}

// One level of `pixels` in `format`, `w` x `h` (0: a 1D image), as a KTX2 file's bytes
std::vector<std::byte> ktx2(VkFormat format, const std::vector<uint8_t>& pixels, uint32_t w, uint32_t h) {
  nv_ktx::Image image;
  image.format     = format;
  image.mip0Width  = w;
  image.mip0Height = h;
  EXPECT_FALSE(image.allocate(1, 0, 1).has_value());
  std::vector<char>& level = image.subresource(0, 0, 0);
  level.resize(pixels.size());
  std::memcpy(level.data(), pixels.data(), pixels.size());
  std::ostringstream out;
  EXPECT_FALSE(image.writeKTX2Stream(out, nv_ktx::WriteSettings{}).has_value());
  const std::string bytes = out.str();
  return {reinterpret_cast<const std::byte*>(bytes.data()), reinterpret_cast<const std::byte*>(bytes.data()) + bytes.size()};
}

// `pixels` (RGB floats, w x h) as a Radiance HDR file's bytes
std::vector<std::byte> hdr(const std::vector<float>& pixels, int w, int h) {
  std::vector<std::byte> out;
  stbi_write_hdr_to_func(
      [](void* context, void* data, int size) {
        auto* bytes = static_cast<std::vector<std::byte>*>(context);
        bytes->insert(bytes->end(), static_cast<std::byte*>(data), static_cast<std::byte*>(data) + size);
      },
      &out, w, h, 3, pixels.data());
  return out;
}

uint8_t at(const fv::scene::Image& image, size_t level, size_t index) {
  return uint8_t(image.levels[level][index]);
}
}  // namespace

TEST(ImageDecode, APngComesWithEveryLevelDownToOnePixel) {
  const std::vector<uint8_t> pixels(4 * 3 * 4, 128);  // 4 x 3
  const auto                 decoded = decodeImage(png(pixels, 4, 3), false);
  ASSERT_TRUE(decoded.ok()) << decoded.error;
  EXPECT_EQ(decoded.image.format, uint32_t(VK_FORMAT_R8G8B8A8_UNORM));
  EXPECT_EQ(decoded.image.width, 4u);
  EXPECT_EQ(decoded.image.height, 3u);
  ASSERT_EQ(decoded.image.levels.size(), 3u);  // 4 x 3, 2 x 1, 1 x 1
  EXPECT_EQ(decoded.image.levels[1].size(), 2u * 1u * 4u);
  EXPECT_EQ(decoded.image.levels[2].size(), 4u);
  EXPECT_EQ(at(decoded.image, 2, 0), 128);
}

TEST(ImageDecode, ColourIsAveragedInLinearLightAndDataAsItIs) {
  // a black pixel and a white one: as colour their mean is half the light, sRGB-encoded 188; as data, 128
  const std::vector<uint8_t> pixels = {0, 0, 0, 0, 255, 255, 255, 255};
  const auto                 colour = decodeImage(png(pixels, 2, 1), true);
  const auto                 data   = decodeImage(png(pixels, 2, 1), false);
  ASSERT_TRUE(colour.ok() && data.ok());
  EXPECT_EQ(colour.image.format, uint32_t(VK_FORMAT_R8G8B8A8_SRGB));
  EXPECT_NEAR(at(colour.image, 1, 0), 188, 1);
  EXPECT_EQ(at(colour.image, 1, 3), 128);  // alpha is linear
  EXPECT_EQ(at(data.image, 1, 0), 128);
}

TEST(ImageDecode, AnOddSizedLevelsLastColumnReachesTheLevelBelow) {
  // 3 x 1, the last pixel red: the 1 x 1 below is a third of it, not the first two's mean
  const std::vector<uint8_t> pixels  = {0, 0, 0, 255, 0, 0, 0, 255, 255, 0, 0, 255};
  const auto                 decoded = decodeImage(png(pixels, 3, 1), false);
  ASSERT_TRUE(decoded.ok()) << decoded.error;
  ASSERT_EQ(decoded.image.levels.size(), 2u);
  EXPECT_EQ(at(decoded.image, 1, 0), 85);
  EXPECT_EQ(at(decoded.image, 1, 3), 255);
}

TEST(ImageDecode, AnRgbKtxComesAsRgbaAndA1dOneAsOneRow) {
  const auto decoded = decodeImage(ktx2(VK_FORMAT_R8G8B8_UNORM, {10, 20, 30, 40, 50, 60}, 2, 0), true);
  ASSERT_TRUE(decoded.ok()) << decoded.error;
  EXPECT_EQ(decoded.image.format, uint32_t(VK_FORMAT_R8G8B8A8_SRGB));  // read as colour
  EXPECT_EQ(decoded.image.width, 2u);
  EXPECT_EQ(decoded.image.height, 1u);
  ASSERT_EQ(decoded.image.levels.size(), 1u);
  const std::vector<uint8_t> expected = {10, 20, 30, 255, 40, 50, 60, 255};
  ASSERT_EQ(decoded.image.levels[0].size(), expected.size());
  for(size_t i = 0; i < expected.size(); ++i)
    EXPECT_EQ(at(decoded.image, 0, i), expected[i]) << i;
  EXPECT_FALSE(decoded.image.decodeSrgb);  // its format decodes it
}

TEST(ImageDecode, ColourInAFormatWithNoSrgbFormIsLeftForTheShaderToDecode) {
  // one 4 x 4 block of BC4, which Basis ETC1S's greys come as (any 8 bytes are a block)
  const std::vector<uint8_t> grey   = {200, 40, 0, 0, 0, 0, 0, 0};
  const auto                 colour = decodeImage(ktx2(VK_FORMAT_BC4_UNORM_BLOCK, grey, 4, 4), true);
  const auto                 data   = decodeImage(ktx2(VK_FORMAT_BC4_UNORM_BLOCK, grey, 4, 4), false);
  ASSERT_TRUE(colour.ok() && data.ok()) << colour.error << data.error;
  EXPECT_EQ(colour.image.format, uint32_t(VK_FORMAT_BC4_UNORM_BLOCK));
  EXPECT_TRUE(colour.image.decodeSrgb);
  EXPECT_FALSE(data.image.decodeSrgb);
}

TEST(ImageDecode, WhatIsntKtx2PngOrJpegIsRefusedWithAReason) {
  const std::vector<std::byte> riff = {std::byte('R'), std::byte('I'), std::byte('F'), std::byte('F'), std::byte(0)};
  EXPECT_FALSE(decodeImage(riff, true).ok());
  EXPECT_FALSE(decodeImage({}, true).ok());
  // a KTX's identifier with nothing after it
  const std::vector<std::byte> ktx = {std::byte(0xAB), std::byte(0x4B), std::byte(0x54), std::byte(0x58), std::byte(0x20)};
  EXPECT_FALSE(decodeImage(ktx, true).error.empty());
}

TEST(ImageDecode, AnHdrEnvironmentComesAsLinearRgbaRowsFromTheTop) {
  // powers of two, which RGBE holds exactly; brighter than 1, as the sun in a sky is
  const std::vector<float> pixels  = {1.0f, 0.5f, 0.25f, 64.0f, 32.0f, 2.0f};
  const auto               decoded = fv::io::decodeEnvironmentImage(hdr(pixels, 2, 1));
  ASSERT_TRUE(decoded.ok()) << decoded.error;
  ASSERT_EQ(decoded.image.width, 2u);
  ASSERT_EQ(decoded.image.height, 1u);
  ASSERT_EQ(decoded.image.pixels.size(), 2u);
  EXPECT_EQ(decoded.image.pixels[0], glm::vec4(1.0f, 0.5f, 0.25f, 1.0f));
  EXPECT_EQ(decoded.image.pixels[1], glm::vec4(64.0f, 32.0f, 2.0f, 1.0f));
}

TEST(ImageDecode, AnEnvironmentThatIsntHdrIsRefusedWithAReason) {
  const std::vector<uint8_t> rgba(4, 255);
  EXPECT_NE(fv::io::decodeEnvironmentImage(png(rgba, 1, 1)).error.find("Radiance HDR"), std::string::npos);
  const std::vector<std::byte> exr = {std::byte{0x76}, std::byte{0x2F}, std::byte{0x31}, std::byte{0x01}, std::byte{0}};
  EXPECT_NE(fv::io::decodeEnvironmentImage(exr).error.find("OpenEXR"), std::string::npos);
  EXPECT_FALSE(fv::io::readEnvironmentImage("no such sky.hdr").ok());
}

TEST(ImageDecode, ACappedImagesLevelsAreTheFullOnesFromTheFirstThatFits) {
  // 8 x 4 of every value, as colour: capped at 2, its levels are the full image's from its 2 x 1 down
  std::vector<uint8_t> pixels(8 * 4 * 4);
  for(size_t i = 0; i < pixels.size(); ++i)
    pixels[i] = uint8_t(i * 7);
  const auto file   = png(pixels, 8, 4);
  const auto full   = decodeImage(file, true);
  const auto capped = decodeImage(file, true, 2);
  const auto small  = decodeImage(file, true, 1);
  ASSERT_TRUE(full.ok() && capped.ok() && small.ok());
  EXPECT_EQ(capped.image.width, 2u);
  EXPECT_EQ(capped.image.height, 1u);
  ASSERT_EQ(capped.image.levels.size(), 2u);
  EXPECT_EQ(capped.image.levels[0], full.image.levels[2]);
  EXPECT_EQ(capped.image.levels[1], full.image.levels[3]);
  EXPECT_EQ(small.image.levels, std::vector<std::vector<std::byte>>{full.image.levels[3]});
  EXPECT_EQ(decodeImage(file, true, 8).image.levels, full.image.levels);  // one that fits is as it is
}

TEST(ImageDecode, ImagesDecodedOneAfterAnotherOnAThreadComeOutWhole) {
  // the decoder's blocks kept between images: a larger image after smaller ones, and the first again
  std::vector<std::vector<std::byte>> files;
  std::vector<std::vector<uint8_t>>   pixels;
  for(const int size : {600, 300, 1100, 600}) {  // large enough for blocks of a megabyte and more
    std::vector<uint8_t>& p = pixels.emplace_back(size_t(size) * size * 4);
    for(size_t i = 0; i < p.size(); ++i)
      p[i] = uint8_t((i * 31 + size) % 251);
    files.push_back(png(p, size, size));
  }
  for(size_t k = 0; k < files.size(); ++k) {
    const auto decoded = decodeImage(files[k], false);
    ASSERT_TRUE(decoded.ok()) << decoded.error;
    ASSERT_EQ(decoded.image.levels[0].size(), pixels[k].size());
    EXPECT_EQ(std::memcmp(decoded.image.levels[0].data(), pixels[k].data(), pixels[k].size()), 0) << k;
  }
  fv::io::releaseDecodeScratch();
  EXPECT_TRUE(decodeImage(files[0], false).ok());
}
