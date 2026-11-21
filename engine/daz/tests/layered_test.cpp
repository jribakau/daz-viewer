#include "engine/daz/layered.hpp"
#include "engine/io/image_decode.hpp"

#include <gtest/gtest.h>

#include <map>

using fv::daz::composite;
using fv::daz::DsonFile;
using fv::daz::ImageLayer;
using fv::daz::isPlainFile;
using fv::daz::LayeredImage;
using fv::daz::layeredImage;
using fv::scene::Image;

namespace {
std::shared_ptr<const DsonFile> parsed(const std::string& text) {
  auto file = DsonFile::parse({reinterpret_cast<const std::byte*>(text.data()), text.size()}, "data/eyes.duf");
  EXPECT_TRUE(file) << file.error();
  return *file;
}

// A w x h RGBA8 image, each texel what `texel` says, with its levels
Image image(uint32_t w, uint32_t h, const std::function<glm::u8vec4(uint32_t, uint32_t)>& texel) {
  Image out{.format = fv::io::rgba8Format(true), .width = w, .height = h};
  auto& top = out.levels.emplace_back(size_t(w) * h * 4);
  for(uint32_t y = 0; y < h; ++y)
    for(uint32_t x = 0; x < w; ++x)
      for(int c = 0; c < 4; ++c)
        top[(size_t(y) * w + x) * 4 + c] = std::byte(texel(x, y)[c]);
  fv::io::makeLevels(out, true);
  return out;
}

glm::u8vec4 texelOf(const Image& image, uint32_t x, uint32_t y) {
  const std::byte* t = image.levels[0].data() + (size_t(y) * image.width + x) * 4;
  return {uint8_t(t[0]), uint8_t(t[1]), uint8_t(t[2]), uint8_t(t[3])};
}

// Reads the images a test gives, by path, as colour or as data
fv::daz::ReadImage reader(const std::map<std::string, Image>& images) {
  return [&images](const std::string& path, bool srgb) -> std::expected<Image, std::string> {
    const auto found = images.find(path);
    if(found == images.end())
      return std::unexpected(path + " isn't there");
    Image read  = found->second;
    read.format = fv::io::rgba8Format(srgb);
    return read;
  };
}
}  // namespace

TEST(DazLayered, TheLayersThatShowAreReadBottomUpWithHowEachBlends) {
  const auto         file = parsed(R"({"image_library": [
    {"id": "Eye Color", "map_size": [4096, 4096], "map": [
      {"label": "Base", "color": [1, 1, 1]},
      {"url": "/Runtime/Textures/Sclera%2001.jpg", "operation": "blend_source_over"},
      {"url": "/Runtime/Textures/Hidden.png", "active": false},
      {"url": "/Runtime/Textures/Faded.png", "transparency": 0},
      {"url": "/Runtime/Textures/Iris.png", "transparency": 0.75, "operation": "alpha_blend"},
      {"color": [0.5, 0.25, 1], "operation": "blend_overlay", "mask": {"url": "/Runtime/Textures/Lips.png", "active": true}},
      {"url": "/Runtime/Textures/Writing.png", "operation": "multiply", "mask": {"url": "/Runtime/Textures/Off.png", "active": false}}]},
    {"id": "Plain", "map": [{"url": "/Runtime/Textures/Skin.jpg"}]}]})");
  const LayeredImage eyes = layeredImage(*file->entry("Eye Color", "image_library"));
  EXPECT_EQ(eyes.width, 4096u);
  ASSERT_EQ(eyes.layers.size(), 5u);
  EXPECT_EQ(eyes.layers[0].path, "");
  EXPECT_EQ(eyes.layers[1].path, "Runtime/Textures/Sclera 01.jpg");
  EXPECT_EQ(eyes.layers[2].path, "Runtime/Textures/Iris.png");
  EXPECT_FLOAT_EQ(eyes.layers[2].opacity, 0.75f);
  EXPECT_EQ(eyes.layers[2].blend, ImageLayer::Blend::Over);
  EXPECT_EQ(eyes.layers[3].blend, ImageLayer::Blend::Overlay);
  EXPECT_EQ(eyes.layers[3].color, glm::vec3(0.5f, 0.25f, 1.0f));
  EXPECT_EQ(eyes.layers[3].mask, "Runtime/Textures/Lips.png");
  EXPECT_EQ(eyes.layers[4].blend, ImageLayer::Blend::Multiply);
  EXPECT_EQ(eyes.layers[4].mask, "");  // its mask is off
  EXPECT_FALSE(isPlainFile(eyes));
  EXPECT_TRUE(isPlainFile(layeredImage(*file->entry("Plain", "image_library"))));
}

// Genesis 9's eyes: the iris, half the sclera's height, at the top of its square
TEST(DazLayered, ALayerLiesAtItsOwnSizeFromTheTopLeftAtTheCanvassScale) {
  const std::map<std::string, Image> images = {
      {"sclera.jpg", image(8, 8, [](uint32_t, uint32_t) { return glm::u8vec4(255, 0, 0, 255); })},
      // the iris on its left half, nothing on its right
      {"iris.png", image(8, 4, [](uint32_t x, uint32_t) { return x < 4 ? glm::u8vec4(0, 255, 0, 255) : glm::u8vec4(0); })}};
  const LayeredImage eyes{.width = 8, .height = 8, .layers = {{.color = glm::vec3(1.0f)}, {.path = "sclera.jpg"}, {.path = "iris.png"}}};
  const auto composed = composite(eyes, 4, true, reader(images));
  ASSERT_TRUE(composed) << composed.error();
  ASSERT_EQ(composed->width, 4u);
  ASSERT_EQ(composed->height, 4u);
  EXPECT_EQ(composed->levels.size(), 3u);  // 4, 2 and 1 texels wide
  EXPECT_EQ(texelOf(*composed, 0, 0), glm::u8vec4(0, 255, 0, 255));
  EXPECT_EQ(texelOf(*composed, 1, 1), glm::u8vec4(0, 255, 0, 255));
  EXPECT_EQ(texelOf(*composed, 3, 0), glm::u8vec4(255, 0, 0, 255));
  EXPECT_EQ(texelOf(*composed, 0, 2), glm::u8vec4(255, 0, 0, 255));  // below the iris
}

TEST(DazLayered, ALayerMovesWhatIsUnderItTowardTheirBlendByItsOpacityAndMask) {
  const std::map<std::string, Image> images = {
      {"mask.png", image(2, 1, [](uint32_t x, uint32_t) { return x == 0 ? glm::u8vec4(255) : glm::u8vec4(0, 0, 0, 255); })}};
  const auto grey = [](float v) { return glm::vec3(v); };
  // over a middle grey: half of a multiply by grey (0.5 toward 0.25), then a screen where the mask is white
  const LayeredImage look{.width  = 2,
                          .height = 1,
                          .layers = {{.color = grey(0.5f)},
                                     {.color = grey(0.5f), .opacity = 0.5f, .blend = ImageLayer::Blend::Multiply},
                                     {.color = grey(0.5f), .blend = ImageLayer::Blend::Screen, .mask = "mask.png"}}};
  const auto         composed = composite(look, 2, false, reader(images));
  ASSERT_TRUE(composed) << composed.error();
  const float multiplied = 0.5f * 0.5f + 0.25f * 0.5f;                  // 0.375
  const float screened   = 1.0f - (1.0f - multiplied) * (1.0f - 0.5f);  // 0.6875
  EXPECT_NEAR(texelOf(*composed, 0, 0).x, screened * 255.0f, 1.0f);
  EXPECT_NEAR(texelOf(*composed, 1, 0).x, multiplied * 255.0f, 1.0f);
  EXPECT_EQ(texelOf(*composed, 1, 0).w, 255);
}

TEST(DazLayered, ALayerThatCantBeReadIsTheError) {
  const std::map<std::string, Image> images;
  const LayeredImage                 look{.width = 2, .height = 2, .layers = {{.path = "lost.png"}}};
  const auto                         composed = composite(look, 2, true, reader(images));
  ASSERT_FALSE(composed);
  EXPECT_NE(composed.error().find("lost.png"), std::string::npos);
}
