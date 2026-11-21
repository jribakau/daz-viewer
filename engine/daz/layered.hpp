#pragma once

#include "engine/daz/dson.hpp"
#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <expected>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace fv::daz {

/// One layer of DAZ's layered image, as an image_library entry's map lists it
struct ImageLayer {
  /// How it blends with what is under it, in the image's own values as an 8-bit editor does
  enum class Blend { Over, Multiply, Screen, Overlay, HardLight, ColorBurn };

  std::string path;                       ///< its file, a library path; empty for a flat colour
  glm::vec3   color   = glm::vec3(1.0f);  ///< a flat layer's colour
  float       opacity = 1.0f;             ///< how much of it shows (DSON's "transparency"), times its alpha
  Blend       blend   = Blend::Over;
  std::string mask;  ///< a library path whose grey says where it shows, past its edge nowhere; empty for none
};

/// DAZ's layered image (an image_library entry of several maps, Genesis 9's eyes: the iris over the
/// sclera): its layers bottom up, each at its own size from the top left of a canvas of the entry's
/// map_size (the iris is the sclera's top half)
struct LayeredImage {
  uint32_t                width  = 0;  ///< the canvas; 0 when the entry doesn't say: its first file's
  uint32_t                height = 0;
  std::vector<ImageLayer> layers;
};

/// The layers of `entry` (an image_library entry) that show: not those turned off or at no opacity
LayeredImage layeredImage(Element entry);

/// Whether a layered image is one file as it is, which needs no compositing
bool isPlainFile(const LayeredImage& image);

/// What a channel's image is called when it is a layered image, followed by "<file>#<id>": the file of
/// the image_library entry and its id, which the loader composites (libraryImage())
constexpr std::string_view kLayeredImage = "layered:";

/// Decodes a layer's file, a library path (`srgb` for colour): all its levels
using ReadImage = std::function<std::expected<scene::Image, std::string>(const std::string& path, bool srgb)>;

/// Lays a layered image's layers over each other into an RGBA8 image with its levels: each pixel moves
/// from what is under it toward the blend of the two by the layer's alpha, its opacity and its mask's
/// grey. At the canvas's size scaled to at most `maxSize` pixels wide, each layer read from its level
/// nearest that scale.
/// @return the image, or why a layer couldn't be read
std::expected<scene::Image, std::string> composite(const LayeredImage& image, uint32_t maxSize, bool srgb, const ReadImage& read);

}  // namespace fv::daz
