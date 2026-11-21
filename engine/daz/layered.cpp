#include "engine/daz/layered.hpp"

#include "engine/daz/material.hpp"
#include "engine/io/image_decode.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>

namespace fv::daz {

namespace {
// what DSON's blend operations start with ("blend_multiply"); some are written without it
constexpr std::string_view kBlendPrefix = "blend_";
// an RGBA8 texel: its bytes, and how many of them are colour
constexpr size_t kRgba   = 4;
constexpr size_t kColour = 3;
constexpr float  kByte   = 255.0f;
// where in a texel a canvas texel's centre is
constexpr float kCentre = 0.5f;
// what overlay, hard light and colour burn turn on: the middle grey, and the darkest a colour burn
// divides by before it is black
constexpr float kMiddle       = 0.5f;
constexpr float kLeastDivisor = 1.0f / kByte;

ImageLayer::Blend blendOf(std::string_view operation) {
  if(operation.starts_with(kBlendPrefix))
    operation.remove_prefix(kBlendPrefix.size());
  using Blend = ImageLayer::Blend;
  if(operation == "multiply")
    return Blend::Multiply;
  if(operation == "screen")
    return Blend::Screen;
  if(operation == "overlay")
    return Blend::Overlay;
  if(operation == "hard_light")
    return Blend::HardLight;
  if(operation == "color_burn")
    return Blend::ColorBurn;
  return Blend::Over;  // source_over, alpha_blend, and what isn't known
}

bool isOn(Element layer) {
  bool active = true;
  if(const auto held = member(layer, "active"))
    (void)held->get_bool().get(active);
  return active;
}

// A colour channel of `base` with `layer` blended into it, both 0 to 1
float blended(ImageLayer::Blend blend, float base, float layer) {
  using Blend = ImageLayer::Blend;
  switch(blend) {
    case Blend::Multiply:
      return base * layer;
    case Blend::Screen:
      return 1.0f - (1.0f - base) * (1.0f - layer);
    case Blend::Overlay:
      return base < kMiddle ? 2.0f * base * layer : 1.0f - 2.0f * (1.0f - base) * (1.0f - layer);
    case Blend::HardLight:
      return layer < kMiddle ? 2.0f * base * layer : 1.0f - 2.0f * (1.0f - base) * (1.0f - layer);
    case Blend::ColorBurn:
      return layer < kLeastDivisor ? (base >= 1.0f ? 1.0f : 0.0f) : 1.0f - std::min(1.0f, (1.0f - base) / layer);
    case Blend::Over:
      break;
  }
  return layer;
}

// A layer's file as the canvas reads it: the level of it nearest the canvas's scale, and where the
// canvas's texels fall in it
class Placed {
public:
  Placed(const scene::Image& image, float scale)
      : m_image(image) {
    // the smallest level at least as wide as the layer shows
    const float shown = float(image.width) * scale;
    m_width = image.width, m_height = image.height;
    while(m_level + 1 < image.levels.size() && float(std::max(m_width / 2, 1u)) >= shown) {
      m_width = std::max(m_width / 2, 1u), m_height = std::max(m_height / 2, 1u);
      ++m_level;
    }
    m_perCanvas = float(m_width) / std::max(shown, 1.0f);
  }

  /// The texel under the canvas's at (x, y), RGBA 0 to 1; none past the layer's edge
  std::optional<glm::vec4> at(uint32_t x, uint32_t y) const {
    const auto lx = uint32_t((float(x) + kCentre) * m_perCanvas), ly = uint32_t((float(y) + kCentre) * m_perCanvas);
    if(lx >= m_width || ly >= m_height)
      return std::nullopt;
    const std::byte* texel = m_image.levels[m_level].data() + (size_t(ly) * m_width + lx) * kRgba;
    return glm::vec4(float(texel[0]), float(texel[1]), float(texel[2]), float(texel[3])) / kByte;
  }

private:
  const scene::Image& m_image;
  size_t              m_level = 0;
  uint32_t            m_width = 0, m_height = 0;
  float               m_perCanvas = 1.0f;  // the level's texels a canvas texel
};
}  // namespace

LayeredImage layeredImage(Element entry) {
  LayeredImage         out;
  simdjson::dom::array size, maps;
  if(const auto held = member(entry, "map_size"); held && held->get_array().get(size) == simdjson::SUCCESS && size.size() >= 2) {
    double width = 0.0, height = 0.0;
    if(size.at(0).get_double().get(width) == simdjson::SUCCESS && size.at(1).get_double().get(height) == simdjson::SUCCESS)
      out.width = uint32_t(std::max(width, 0.0)), out.height = uint32_t(std::max(height, 0.0));
  }
  if(const auto held = member(entry, "map"); !held || held->get_array().get(maps) != simdjson::SUCCESS)
    return out;
  for(const Element map : maps) {
    ImageLayer layer{.path    = libraryPath(textOf(map, "url")),
                     .opacity = float(std::clamp(numberOf(map, "transparency", 1.0), 0.0, 1.0)),
                     .blend   = blendOf(textOf(map, "operation"))};
    if(!isOn(map) || layer.opacity <= 0.0f)
      continue;
    simdjson::dom::array color;
    if(const auto held = member(map, "color"); held && held->get_array().get(color) == simdjson::SUCCESS && color.size() >= 3)
      for(size_t c = 0; c < kColour; ++c)
        layer.color[glm::length_t(c)] = float(color.at(c).get_double().value_unsafe());
    if(const auto mask = member(map, "mask"); mask && isOn(*mask))
      layer.mask = libraryPath(textOf(*mask, "url"));
    out.layers.push_back(std::move(layer));
  }
  return out;
}

bool isPlainFile(const LayeredImage& image) {
  if(image.layers.size() != 1)
    return false;
  const ImageLayer& only = image.layers.front();
  return !only.path.empty() && only.opacity >= 1.0f && only.mask.empty();
}

std::expected<scene::Image, std::string> composite(const LayeredImage& image, uint32_t maxSize, bool srgb, const ReadImage& read) {
  // each layer's file and mask, read
  std::vector<std::optional<scene::Image>> files(image.layers.size()), masks(image.layers.size());
  for(size_t i = 0; i < image.layers.size(); ++i)
    for(auto [path, into, colour] :
        {std::tuple(&image.layers[i].path, &files[i], srgb), std::tuple(&image.layers[i].mask, &masks[i], false)}) {
      if(path->empty())
        continue;
      auto decoded = read(*path, colour);
      if(!decoded)
        return std::unexpected(decoded.error());
      if(decoded->format != io::rgba8Format(colour) || decoded->levels.empty())
        return std::unexpected(std::format("{} is compressed: a layered image's layers are composited from PNG and JPEG", *path));
      *into = std::move(*decoded);
    }

  // the canvas: the entry's size, else its first file's; at most maxSize wide
  uint32_t width = image.width, height = image.height;
  for(const auto& file : files)
    if((width == 0 || height == 0) && file)
      width = file->width, height = file->height;
  if(width == 0 || height == 0)
    return std::unexpected("a layered image with no size and no file to take one from");
  const float    scale = std::min(1.0f, float(maxSize) / float(std::max(width, height)));
  const uint32_t w     = std::max(uint32_t(std::lround(float(width) * scale)), 1u);
  const uint32_t h     = std::max(uint32_t(std::lround(float(height) * scale)), 1u);

  std::vector<glm::vec4> canvas(size_t(w) * h, glm::vec4(0.0f));
  for(size_t i = 0; i < image.layers.size(); ++i) {
    const ImageLayer&     layer = image.layers[i];
    std::optional<Placed> file, mask;
    if(files[i])
      file.emplace(*files[i], scale);
    if(masks[i])
      mask.emplace(*masks[i], scale);
    for(uint32_t y = 0; y < h; ++y)
      for(uint32_t x = 0; x < w; ++x) {
        const std::optional<glm::vec4> texel = file ? file->at(x, y) : std::optional(glm::vec4(layer.color, 1.0f));
        if(!texel)
          continue;
        float shows = texel->w * layer.opacity;
        if(mask) {
          const auto grey = mask->at(x, y);
          shows *= grey ? grey->x : 0.0f;
        }
        if(shows <= 0.0f)
          continue;
        glm::vec4& under = canvas[size_t(y) * w + x];
        // what it blends to: the layer itself where nothing is under it yet
        glm::vec3 toward(*texel);
        if(under.w > 0.0f)
          for(glm::length_t c = 0; c < glm::length_t(kColour); ++c)
            toward[c] = blended(layer.blend, under[c], (*texel)[c]);
        const float alpha = shows + under.w * (1.0f - shows);
        under             = glm::vec4((toward * shows + glm::vec3(under) * under.w * (1.0f - shows)) / alpha, alpha);
      }
  }

  scene::Image            out{.format = io::rgba8Format(srgb), .width = w, .height = h};
  std::vector<std::byte>& top = out.levels.emplace_back(canvas.size() * kRgba);
  for(size_t t = 0; t < canvas.size(); ++t)
    for(size_t c = 0; c < kRgba; ++c)
      top[t * kRgba + c] = std::byte(uint8_t(std::clamp(canvas[t][glm::length_t(c)] * kByte + kCentre, 0.0f, kByte)));
  io::makeLevels(out, srgb);
  return out;
}

}  // namespace fv::daz
