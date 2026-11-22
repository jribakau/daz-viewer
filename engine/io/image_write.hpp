#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace fv::io {

/// The files a picture is saved as
enum class ImageFileFormat : uint8_t {
  Png,   ///< 8-bit sRGB, lossless
  Jpeg,  ///< 8-bit sRGB, at kJpegQuality
  Exr,   ///< OpenEXR: linear half floats, ZIP-compressed
};

/// The quality a JPEG is saved at, of stb_image_write's 1 to 100: past 90 it keeps the colour at full
/// resolution, and a picture's grain and fine detail don't block up; 100 nearly doubles the file for
/// little more
constexpr int kJpegQuality = 95;

/// The format a file name asks for by its extension (.png; .jpg or .jpeg; .exr; in any case); none for
/// another or none
std::optional<ImageFileFormat> imageFileFormatOf(const std::filesystem::path& path);

/// An 8-bit sRGB-encoded picture: `width` x `height` pixels of red, green and blue, rows top first
struct Rgb8Image {
  uint32_t             width  = 0;
  uint32_t             height = 0;
  std::vector<uint8_t> pixels;
};

/// A linear picture: `width` x `height` pixels of red, green and blue floats (Rec. 709), rows top first
struct RgbFloatImage {
  uint32_t           width  = 0;
  uint32_t           height = 0;
  std::vector<float> pixels;
};

/// An image file's bytes, or why they couldn't be made
struct EncodedImage {
  std::vector<std::byte> bytes;
  std::string            error;  ///< empty on success
  bool                   ok() const { return error.empty(); }
};

/// Encodes `image` as a PNG or a JPEG (stb_image_write); an Exr `format` is refused
[[nodiscard]] EncodedImage encodeImage(const Rgb8Image& image, ImageFileFormat format);
/// Encodes `width` x `height` pixels of `channels` 8-bit channels each (1 grey, 2 grey and alpha, 3 RGB,
/// 4 RGBA), rows top first, as a PNG (stb_image_write)
[[nodiscard]] EncodedImage encodePng(uint32_t width, uint32_t height, uint32_t channels, std::span<const uint8_t> pixels);
/// Encodes `image` as an OpenEXR of half floats, R, G and B (tinyexr, basis_universal's copy)
[[nodiscard]] EncodedImage encodeExr(const RgbFloatImage& image);

/// Writes `bytes` as the file at `path`, in place of any there; a file it couldn't write whole is removed
/// @return what went wrong, for the user; empty on success
[[nodiscard]] std::string writeImageFile(const std::filesystem::path& path, std::span<const std::byte> bytes);

}  // namespace fv::io
