#pragma once

#include "engine/scene/scene.hpp"

#include <cstddef>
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

}  // namespace fv::io
