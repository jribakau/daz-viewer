#pragma once

#include "engine/scene/scene.hpp"
#include "engine/scene/surroundings.hpp"

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>

namespace fv::io {

/// An image decoded for the GPU, or why it couldn't be
struct DecodedImage {
  scene::Image image;
  std::string  error;  ///< empty on success
  bool         ok() const { return error.empty(); }
};

/// Decodes an image file's bytes for the GPU: KTX2 (nv_ktx: its levels as they are, Basis Universal
/// transcoded to BC7 and Zstandard inflated), PNG or JPEG (stb_image: RGBA8, each level made from the
/// one above by a box filter, in linear light for colour). `srgb` for an image read as colour (a base
/// colour); data (roughness, normals) is linear. Volumes, cube maps and arrays are refused.
[[nodiscard]] DecodedImage decodeImage(std::span<const std::byte> bytes, bool srgb);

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
