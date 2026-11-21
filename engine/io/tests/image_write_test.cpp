#include "engine/io/image_write.hpp"

#include <3rdparty/tinyexr.h>  // basis_universal's, to read the EXR back
#include <gtest/gtest.h>
#include <stb_image.h>  // its code is image_decode.cpp's

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>

using fv::io::encodeExr;
using fv::io::encodeImage;
using fv::io::ImageFileFormat;
using fv::io::imageFileFormatOf;
using fv::io::Rgb8Image;
using fv::io::RgbFloatImage;
using fv::io::writeImageFile;

namespace {
// A `width` x `height` picture of smooth ramps, which a JPEG keeps close
Rgb8Image ramps(uint32_t width, uint32_t height) {
  Rgb8Image image{.width = width, .height = height};
  for(uint32_t y = 0; y < height; ++y)
    for(uint32_t x = 0; x < width; ++x)
      image.pixels.insert(image.pixels.end(), {uint8_t(x * 255 / (width - 1)), uint8_t(y * 255 / (height - 1)), uint8_t(128)});
  return image;
}

// The 8-bit RGB pixels an encoded PNG or JPEG decodes to, and its size
struct Decoded {
  int                  width = 0, height = 0;
  std::vector<uint8_t> pixels;
};
Decoded decode(const std::vector<std::byte>& bytes) {
  Decoded  out;
  int      channels = 0;
  stbi_uc* pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()), int(bytes.size()), &out.width,
                                          &out.height, &channels, 3);
  if(pixels) {
    out.pixels.assign(pixels, pixels + size_t(out.width) * out.height * 3);
    stbi_image_free(pixels);
  }
  return out;
}

std::vector<std::byte> readFile(const std::filesystem::path& path) {
  std::ifstream           in(path, std::ios::binary);
  const std::vector<char> chars{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  const auto*             begin = reinterpret_cast<const std::byte*>(chars.data());
  return {begin, begin + chars.size()};
}
}  // namespace

TEST(ImageWrite, AFilesFormatIsItsExtensionsInAnyCase) {
  EXPECT_EQ(imageFileFormatOf("render.png"), ImageFileFormat::Png);
  EXPECT_EQ(imageFileFormatOf("C:/a/b/Render.PNG"), ImageFileFormat::Png);
  EXPECT_EQ(imageFileFormatOf("render.jpg"), ImageFileFormat::Jpeg);
  EXPECT_EQ(imageFileFormatOf("render.JPEG"), ImageFileFormat::Jpeg);
  EXPECT_EQ(imageFileFormatOf("render.exr"), ImageFileFormat::Exr);
  EXPECT_EQ(imageFileFormatOf("render.bmp"), std::nullopt);
  EXPECT_EQ(imageFileFormatOf("render"), std::nullopt);
  EXPECT_EQ(imageFileFormatOf("render.png.txt"), std::nullopt);
}

TEST(ImageWrite, APngDecodesToThePixelsItWasGiven) {
  const Rgb8Image image   = ramps(37, 21);  // odd sizes: rows of no round width
  const auto      encoded = encodeImage(image, ImageFileFormat::Png);
  ASSERT_TRUE(encoded.ok()) << encoded.error;
  const Decoded decoded = decode(encoded.bytes);
  EXPECT_EQ(decoded.width, 37);
  EXPECT_EQ(decoded.height, 21);
  EXPECT_EQ(decoded.pixels, image.pixels);
}

TEST(ImageWrite, AJpegDecodesCloseToThePixelsItWasGiven) {
  const Rgb8Image image   = ramps(64, 48);
  const auto      encoded = encodeImage(image, ImageFileFormat::Jpeg);
  ASSERT_TRUE(encoded.ok()) << encoded.error;
  const Decoded decoded = decode(encoded.bytes);
  ASSERT_EQ(decoded.width, 64);
  ASSERT_EQ(decoded.height, 48);
  ASSERT_EQ(decoded.pixels.size(), image.pixels.size());
  for(size_t i = 0; i < image.pixels.size(); ++i)
    ASSERT_NEAR(decoded.pixels[i], image.pixels[i], 6) << i;  // at its quality, a few levels off at most
}

TEST(ImageWrite, AnExrKeepsTheLightPastOneAndBelowZeroInHalfFloats) {
  const RgbFloatImage image{.width  = 3,
                            .height = 2,
                            .pixels = {0.0f, 0.18f, 1.0f, 2.5f, 100.0f, 60000.0f, -0.25f, 0.5f, 0.001f, 1.0f, 1.0f,
                                       1.0f, 0.333f, 0.666f, 0.999f, 8.0f, 4.0f, 2.0f}};
  const auto          encoded = encodeExr(image);
  ASSERT_TRUE(encoded.ok()) << encoded.error;
  float*      rgba  = nullptr;
  int         width = 0, height = 0;
  const char* error = nullptr;
  ASSERT_EQ(LoadEXRFromMemory(&rgba, &width, &height, reinterpret_cast<const unsigned char*>(encoded.bytes.data()),
                              encoded.bytes.size(), &error),
            TINYEXR_SUCCESS)
      << (error ? error : "");
  ASSERT_EQ(width, 3);
  ASSERT_EQ(height, 2);
  for(size_t i = 0; i < 6; ++i)
    for(size_t c = 0; c < 3; ++c) {
      const float given = image.pixels[i * 3 + c], read = rgba[i * 4 + c];
      EXPECT_NEAR(read, given, std::abs(given) * 1e-3f + 1e-4f) << i << ", " << c;  // a half's precision
    }
  EXPECT_EQ(rgba[3], 1.0f);  // no alpha in the file: opaque
  std::free(rgba);
}

TEST(ImageWrite, APictureOfTheWrongSizeOrFormatIsRefused) {
  Rgb8Image image = ramps(4, 4);
  image.pixels.pop_back();
  EXPECT_FALSE(encodeImage(image, ImageFileFormat::Png).ok());
  EXPECT_FALSE(encodeImage(ramps(4, 4), ImageFileFormat::Exr).ok());
  EXPECT_FALSE(encodeExr(RgbFloatImage{.width = 2, .height = 2, .pixels = {1.0f}}).ok());
  EXPECT_FALSE(encodeExr(RgbFloatImage{}).ok());
}

TEST(ImageWrite, AFileIsWrittenWholeUnderAUtf8Name) {
  const std::filesystem::path path =
      std::filesystem::path(testing::TempDir()) / std::filesystem::path(u8"fv_image_write_ž_渲染.png");
  const auto encoded = encodeImage(ramps(8, 8), ImageFileFormat::Png);
  ASSERT_TRUE(encoded.ok());
  ASSERT_EQ(writeImageFile(path, encoded.bytes), "");
  EXPECT_EQ(readFile(path), encoded.bytes);
  // again, in place of it
  const auto smaller = encodeImage(ramps(2, 2), ImageFileFormat::Png);
  ASSERT_EQ(writeImageFile(path, smaller.bytes), "");
  EXPECT_EQ(readFile(path), smaller.bytes);
  std::filesystem::remove(path);
}

TEST(ImageWrite, AFileInAFolderThatIsntThereIsAnError) {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_image_write_no_folder" / "render.png";
  const std::byte bytes[] = {std::byte{1}};
  EXPECT_NE(writeImageFile(path, bytes), "");
  EXPECT_FALSE(std::filesystem::exists(path));
}
