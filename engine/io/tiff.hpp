#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace fv::io {

/// An image's pixels, four bytes each (red, green, blue, alpha), rows top first
struct Rgba8Pixels {
  uint32_t               width  = 0;
  uint32_t               height = 0;
  std::vector<std::byte> pixels;
};

/// Whether `bytes` start as a TIFF does (classic TIFF, either byte order)
bool isTiff(std::span<const std::byte> bytes);

/// A TIFF's first image as RGBA8: grey, RGB or RGBA, chunky, in strips or tiles, uncompressed or LZW,
/// Deflate or PackBits compressed (with or without the horizontal predictor), of 8 or 16 bits a
/// sample (16 taken to their high byte) or 32-bit floats (0 to 1 taken to 0 to 255); a grey of no
/// alpha is opaque. What DAZ content ships, but JPEG-compressed TIFFs and palettes.
/// @return its pixels, or why it can't be read
[[nodiscard]] std::expected<Rgba8Pixels, std::string> decodeTiff(std::span<const std::byte> bytes);

}  // namespace fv::io
