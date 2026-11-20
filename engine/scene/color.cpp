#include "engine/scene/color.hpp"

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

}  // namespace

glm::vec3 linearFromSrgb(uint32_t rgb) {
  // the channel `fromLow` bytes up from the lowest: blue 0, green 1, red 2
  const auto channel = [&](int fromLow) { return float(decode(uint8_t(rgb >> (fromLow * kBitsPerChannel)))); };
  return glm::vec3(channel(2), channel(1), channel(0));
}

}  // namespace fv::scene
