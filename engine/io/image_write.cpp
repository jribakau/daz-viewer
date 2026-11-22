#include "engine/io/image_write.hpp"

#include <3rdparty/tinyexr.h>  // basis_universal's copy, its code compiled into basisu (nvimageformats')

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <format>
#include <fstream>
#include <memory>
#include <system_error>

// stb_image_write's code, here only, its functions this file's own (nvvk compiles another copy of
// them): the PNG and JPEG writers, into memory
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace fv::io {

namespace {
// The channels of the pictures saved: red, green and blue, opaque
constexpr int kRgbChannels = 3;
// tinyexr's flag for half floats in the file (SaveEXRToMemory's save_as_fp16)
constexpr int kExrHalf = 1;

// Lower-case ASCII, for an extension's comparison
std::wstring lowered(std::wstring text) {
  std::ranges::transform(text, text.begin(),
                         [](wchar_t c) { return c >= L'A' && c <= L'Z' ? wchar_t(c - L'A' + L'a') : c; });
  return text;
}

// Gives back what tinyexr allocated
struct FreeExr {
  void operator()(const unsigned char* bytes) const { std::free(const_cast<unsigned char*>(bytes)); }
};

// What stb_image_write hands its writer, appended to the bytes `context` points at
void appendBytes(void* context, void* data, int size) {
  auto*       bytes = static_cast<std::vector<std::byte>*>(context);
  const auto* begin = static_cast<const std::byte*>(data);
  bytes->insert(bytes->end(), begin, begin + size);
}
}  // namespace

std::optional<ImageFileFormat> imageFileFormatOf(const std::filesystem::path& path) {
  const std::wstring extension = lowered(path.extension().wstring());
  if(extension == L".png")
    return ImageFileFormat::Png;
  if(extension == L".jpg" || extension == L".jpeg")
    return ImageFileFormat::Jpeg;
  if(extension == L".exr")
    return ImageFileFormat::Exr;
  return std::nullopt;
}

EncodedImage encodeImage(const Rgb8Image& image, ImageFileFormat format) {
  if(image.width == 0 || image.height == 0 || image.pixels.size() != size_t(image.width) * image.height * kRgbChannels)
    return {.error = std::format("the picture is {} bytes for {} x {} pixels", image.pixels.size(), image.width, image.height)};
  EncodedImage encoded;
  int          written = 0;
  const int    w = int(image.width), h = int(image.height);
  switch(format) {
    case ImageFileFormat::Png:
      written = stbi_write_png_to_func(appendBytes, &encoded.bytes, w, h, kRgbChannels, image.pixels.data(), w * kRgbChannels);
      break;
    case ImageFileFormat::Jpeg:
      written = stbi_write_jpg_to_func(appendBytes, &encoded.bytes, w, h, kRgbChannels, image.pixels.data(), kJpegQuality);
      break;
    case ImageFileFormat::Exr:
      return {.error = "an 8-bit picture isn't saved as an EXR"};
  }
  if(!written || encoded.bytes.empty())
    return {.error = format == ImageFileFormat::Png ? "the PNG encoder failed" : "the JPEG encoder failed"};
  return encoded;
}

EncodedImage encodePng(uint32_t width, uint32_t height, uint32_t channels, std::span<const uint8_t> pixels) {
  constexpr uint32_t kMostChannels = 4;
  if(width == 0 || height == 0 || channels == 0 || channels > kMostChannels || pixels.size() != size_t(width) * height * channels)
    return {.error = std::format("the image is {} bytes for {} x {} pixels of {} channels", pixels.size(), width, height, channels)};
  EncodedImage encoded;
  const int    w = int(width), h = int(height), c = int(channels);
  if(!stbi_write_png_to_func(appendBytes, &encoded.bytes, w, h, c, pixels.data(), w * c) || encoded.bytes.empty())
    return {.error = "the PNG encoder failed"};
  return encoded;
}

EncodedImage encodeExr(const RgbFloatImage& image) {
  if(image.width == 0 || image.height == 0 || image.pixels.size() != size_t(image.width) * image.height * kRgbChannels)
    return {.error = std::format("the picture is {} floats for {} x {} pixels", image.pixels.size(), image.width, image.height)};
  const unsigned char* buffer = nullptr;
  const char*          error  = nullptr;
  const int            size =
      SaveEXRToMemory(image.pixels.data(), int(image.width), int(image.height), kRgbChannels, kExrHalf, &buffer, &error);
  const std::unique_ptr<const unsigned char, FreeExr> owned(buffer);
  if(size <= 0) {
    EncodedImage failed{.error = std::format("the EXR encoder failed: {}", error ? error : "no reason given")};
    FreeEXRErrorMessage(error);
    return failed;
  }
  const auto* begin = reinterpret_cast<const std::byte*>(buffer);
  return {.bytes = std::vector<std::byte>(begin, begin + size)};
}

std::string writeImageFile(const std::filesystem::path& path, std::span<const std::byte> bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if(!out.is_open())
    return std::format("it can't be written there ({})", std::generic_category().message(errno));
  out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
  out.close();
  if(out.fail()) {
    const std::string why = std::generic_category().message(errno);
    std::error_code   unremoved;  // what was written of it is of no use
    std::filesystem::remove(path, unremoved);
    return std::format("it couldn't be written whole ({})", why);
  }
  return {};
}

}  // namespace fv::io
