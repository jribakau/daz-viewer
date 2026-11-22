#include "engine/scene/color.hpp"

#include <algorithm>
#include <cmath>

namespace fv::scene {

namespace {

// sRGB's decoding: the linear segment's end and slope, and the curve's offset and exponent
constexpr double kSrgbLinearEnd  = 0.04045;
constexpr double kSrgbSlope      = 12.92;
constexpr double kSrgbOffset     = 0.055;
constexpr double kSrgbExponent   = 2.4;
constexpr double kEightBitMax    = 255.0;
constexpr int    kBitsPerChannel = 8;

double decode(uint8_t value) {
  const double v = value / kEightBitMax;
  return v <= kSrgbLinearEnd ? v / kSrgbSlope : std::pow((v + kSrgbOffset) / (1.0 + kSrgbOffset), kSrgbExponent);
}

uint32_t encode(float linear) {
  const double l = std::clamp(double(linear), 0.0, 1.0);  // NaN: 0
  const double v = l <= kSrgbLinearEnd / kSrgbSlope ? l * kSrgbSlope :
                                                      (1.0 + kSrgbOffset) * std::pow(l, 1.0 / kSrgbExponent) - kSrgbOffset;
  return uint32_t(std::lround(v * kEightBitMax));
}

}  // namespace

glm::vec3 linearFromSrgb(uint32_t rgb) {
  // the channel `fromLow` bytes up from the lowest: blue 0, green 1, red 2
  const auto channel = [&](int fromLow) { return float(decode(uint8_t(rgb >> (fromLow * kBitsPerChannel)))); };
  return glm::vec3(channel(2), channel(1), channel(0));
}

uint32_t srgbFromLinear(glm::vec3 linear) {
  return packRgb8(encode(linear.x), encode(linear.y), encode(linear.z));
}

uint32_t packRgb8(uint32_t red, uint32_t green, uint32_t blue) {
  const auto byte = [](uint32_t value) { return std::min(value, uint32_t(kEightBitMax)); };
  return byte(red) << (2 * kBitsPerChannel) | byte(green) << kBitsPerChannel | byte(blue);
}

glm::vec3 srgbChannels(uint32_t rgb) {
  // the channel `fromLow` bytes up from the lowest: blue 0, green 1, red 2
  const auto channel = [&](int fromLow) { return float(uint8_t(rgb >> (fromLow * kBitsPerChannel)) / kEightBitMax); };
  return glm::vec3(channel(2), channel(1), channel(0));
}

}  // namespace fv::scene
