#include "engine/scene/lighting.hpp"

#include "engine/scene/camera.hpp"  // kDegree

#include <algorithm>
#include <cmath>
#include <numbers>

namespace fv::scene {

namespace {

// sRGB's decoding: the linear segment's end and slope, and the curve's offset and exponent
constexpr double kSrgbLinearEnd  = 0.04045;
constexpr double kSrgbSlope      = 12.92;
constexpr double kSrgbOffset     = 0.055;
constexpr double kSrgbExponent   = 2.4;
constexpr double kEightBitMax    = 255.0;
constexpr int    kBitsPerChannel = 8;

// environmentBlur: a width the app takes when there is no image, and how much sharper than the
// blurriness's own level it is (matched by eye against three's blur on the studio)
constexpr double kBlurDefaultWidth  = 2048.0;
constexpr double kBlurSharperLevels = 1.0;

// The studio (studioImage), as the app has it. The room: walls from kRoomBase at the bottom rising by
// kRoomRise times t^kRoomRisePower toward the ceiling (t from 0 down to 1 up), and below the horizon the
// floor's colour taking over within 1/kFloorBlend of it.
const glm::dvec3 kRoomBase{0.08, 0.085, 0.095};
const glm::dvec3 kRoomRise{0.32, 0.33, 0.35};
constexpr double kRoomRisePower = 1.5;
const glm::dvec3 kFloorColor{0.05, 0.05, 0.055};
constexpr double kFloorBlend = 4.0;

// A soft panel of light: a cap about `toward` (as written, not quite unit) of `size` in cosine, its
// light rising with the square of how far into the cap a direction is, `strength` times `tint`
struct Panel {
  glm::dvec3 toward;
  double     size;
  double     strength;
  glm::dvec3 tint;
};
// The overhead softbox, and the two the app calls a warm key front-right and a cool rim back-left:
// named for where the generator puts them, which getSphericalUv's half turn shows on the opposite side
const Panel kPanels[] = {
    {{0.0, 1.0, 0.0}, 0.12, 6.0, {1.0, 1.0, 1.0}},
    {{0.6, 0.35, 0.72}, 0.08, 9.0, {1.0, 0.93, 0.82}},
    {{-0.7, 0.25, -0.67}, 0.06, 5.0, {0.75, 0.85, 1.0}},
};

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

glm::vec3 Sun::direction() const {
  const float az = azimuthDeg * kDegree, el = elevationDeg * kDegree;
  return {std::cos(el) * std::sin(az), std::sin(el), std::cos(el) * std::cos(az)};
}

float environmentBlur(float blurriness, uint32_t width, uint32_t height) {
  if(!(blurriness > 0.0f))
    return 0.0f;
  const double w      = width ? double(width) : kBlurDefaultWidth;
  const double h      = height ? double(height) : w / 2.0;
  const double levels = std::floor(std::log2(std::max(w, h)));
  if(!(levels > 0.0))  // a pixel-wide image has no smaller levels to blur with
    return 0.0f;
  const double level = std::log2(blurriness * w / (2.0 * std::numbers::pi)) - kBlurSharperLevels;
  return float(std::clamp(level / levels, 0.0, 1.0));
}

std::vector<glm::vec4> studioImage(uint32_t width, uint32_t height) {
  std::vector<glm::vec4> image(size_t(width) * height);
  for(uint32_t j = 0; j < height; ++j) {
    const double theta = (j + 0.5) / height * std::numbers::pi;  // 0 up
    const double y = std::cos(theta), r = std::sin(theta);
    for(uint32_t i = 0; i < width; ++i) {
      const double     phi = (i + 0.5) / width * 2.0 * std::numbers::pi;
      const glm::dvec3 dir(r * std::cos(phi), y, r * std::sin(phi));

      glm::dvec3 color = kRoomBase + kRoomRise * std::pow(y * 0.5 + 0.5, kRoomRisePower);
      if(y < 0.0)
        color = glm::mix(color, kFloorColor, std::min(1.0, -y * kFloorBlend));
      for(const Panel& panel : kPanels) {
        const double into = std::max(0.0, (glm::dot(panel.toward, dir) - (1.0 - panel.size)) / panel.size);
        color += into * into * panel.strength * panel.tint;
      }
      image[size_t(j) * width + i] = glm::vec4(glm::vec3(color), 1.0f);
    }
  }
  return image;
}

}  // namespace fv::scene
