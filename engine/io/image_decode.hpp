#pragma once

#include "engine/scene/scene.hpp"
#include "engine/scene/surroundings.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <span>
#include <string>

namespace fv::io {

/// An image decoded for the GPU, or why it couldn't be
struct DecodedImage {
  scene::Image image;
  std::string  error;  ///< empty on success
  bool         ok() const { return error.empty(); }
};

/// No cap on decodeImage's size: an image's every level
constexpr uint32_t kFullSize = std::numeric_limits<uint32_t>::max();

/// Decodes an image file's bytes for the GPU: KTX2 (nv_ktx: its levels as they are, Basis Universal
/// transcoded to BC7 and Zstandard inflated), PNG or JPEG (stb_image), or TIFF (io::decodeTiff): RGBA8,
/// each level made from the one above by a box filter, in linear light for colour. `srgb` for an image read as colour (a base
/// colour); data (roughness, normals) is linear. Volumes, cube maps and arrays are refused. Its levels
/// start at the largest no wider or taller than `maxSize` (or its smallest): a larger one's are made
/// from the decoded pixels and dropped, those pixels never copied.
[[nodiscard]] DecodedImage decodeImage(std::span<const std::byte> bytes, bool srgb, uint32_t maxSize = kFullSize);
/// Whether `bytes` begin as a file decodeImage reads (KTX2, PNG, JPEG, TIFF), by their signature alone
bool isDecodableImage(std::span<const std::byte> bytes);

/// Gives back the memory this thread keeps for decoding its next image: decodeImage keeps its
/// decoder's large blocks on the thread that used them (up to a 4K JPEG's), which a thread that ends
/// gives back by itself, and one that lives on after a batch of images (an importer's) calls this
void releaseDecodeScratch();

/// The format (a VkFormat) of an RGBA8 image decodeImage makes: sRGB-encoded colour when `srgb`
uint32_t rgba8Format(bool srgb);

/// Makes an RGBA8 image's levels below its first (any there are replaced), each from the one above by
/// decodeImage's box filter: its colour in linear light when `srgb`, its alpha as it is
void makeLevels(scene::Image& image, bool srgb);

/// An environment image decoded, or why it couldn't be
struct DecodedEnvironment {
  scene::EnvironmentImage image;
  std::string             error;  ///< empty on success
  bool                    ok() const { return error.empty(); }
};

/// The widest environment image taken, in pixels: the GPU's usual largest image (Vulkan's
/// maxImageDimension2D on desktop GPUs); a 16k HDR is already 1.4 GB on it with its levels
constexpr uint32_t kMaxEnvironmentWidth = 16384;

/// Decodes a Radiance HDR file's bytes (stb_image) into linear RGBA floats, its alpha 1. OpenEXR, and
/// an image wider than kMaxEnvironmentWidth, are refused.
[[nodiscard]] DecodedEnvironment decodeEnvironmentImage(std::span<const std::byte> bytes);
/// Reads an environment image file (decodeEnvironmentImage); its error names the file
[[nodiscard]] DecodedEnvironment readEnvironmentImage(const std::filesystem::path& path);

}  // namespace fv::io
