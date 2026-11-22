#include "engine/daz/recolour.hpp"

#include "engine/io/image_decode.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace fv::daz {

namespace {
// The old app's tint (texcache.rs): how far a texel's lightness departure from the mean follows the
// target's lightness over the mean, so dark hair made blonde keeps its strands apart without blowing its
// highlights out; the share of its own hue and chroma departure it keeps; and the most its chroma is
// scaled by its lightness over the target's
constexpr float kRecolourGainLeast  = 0.5f;
constexpr float kRecolourGainMost   = 1.5f;
constexpr float kRecolourVariation  = 0.5f;
constexpr float kRecolourChromaMost = 1.5f;
// a lightness or a colour channel below this is taken as this, so a black mean divides by something
constexpr float kLeastMean = 1e-3f;
// the mean is taken over the first level at most this wide, pixels: a mean needs no more than a quarter
// of a 4K map (the old app's reference_mean)
constexpr uint32_t kMeanWidth = 1024;

// an RGBA8 texel: its bytes, its alpha's, and a byte's top
constexpr size_t kRgba    = 4;
constexpr size_t kAlpha   = 3;
constexpr float  kByteMax = 255.0f;
// sRGB's decoding (IEC 61966-2-1), as scene::linearFromSrgb has it
constexpr float kSrgbLinearEnd = 0.04045f;
constexpr float kSrgbSlope     = 12.92f;
constexpr float kSrgbOffset    = 0.055f;
constexpr float kSrgbExponent  = 2.4f;
// linear light to a byte through a table this long, 0 to 1: fine enough that no byte is missed
constexpr size_t kEncodeSteps = 16384;

// Oklab (Björn Ottosson's): linear sRGB to its cone responses, their cube roots to L, a and b; and back
constexpr float kToLms[3][3]   = {{0.4122214708f, 0.5363325363f, 0.0514459929f},
                                  {0.2119034982f, 0.6806995451f, 0.1073969566f},
                                  {0.0883024619f, 0.2817188376f, 0.6299787005f}};
constexpr float kToLab[3][3]   = {{0.2104542553f, 0.7936177850f, -0.0040720468f},
                                  {1.9779984951f, -2.4285922050f, 0.4505937099f},
                                  {0.0259040371f, 0.7827717662f, -0.8086757660f}};
constexpr float kFromLab[3][3] = {{1.0f, 0.3963377774f, 0.2158037573f},
                                  {1.0f, -0.1055613458f, -0.0638541728f},
                                  {1.0f, -0.0894841775f, -1.2914855480f}};
constexpr float kFromLms[3][3] = {{4.0767416621f, -3.3077115913f, 0.2309699292f},
                                  {-1.2684380046f, 2.6097574011f, -0.3413193965f},
                                  {-0.0041960863f, -0.7034186147f, 1.7076147010f}};

glm::vec3 times(const float (&m)[3][3], const glm::vec3& v) {
  return {m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z, m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
          m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z};
}

glm::vec3 oklab(const glm::vec3& linear) {
  const glm::vec3 lms = times(kToLms, linear);
  return times(kToLab, glm::vec3(std::cbrt(lms.x), std::cbrt(lms.y), std::cbrt(lms.z)));
}

glm::vec3 linearOf(const glm::vec3& lab) {
  const glm::vec3 root = times(kFromLab, lab);
  return times(kFromLms, root * root * root);
}

// A byte's light, and light's byte, as the image is encoded
struct Coding {
  std::array<float, 256> decode{};
  std::vector<std::byte> encode;
  explicit Coding(bool srgb)
      : encode(kEncodeSteps + 1) {
    for(size_t v = 0; v < decode.size(); ++v) {
      const float x = float(v) / kByteMax;
      decode[v]     = !srgb               ? x :
                      x <= kSrgbLinearEnd ? x / kSrgbSlope :
                                            std::pow((x + kSrgbOffset) / (1.0f + kSrgbOffset), kSrgbExponent);
    }
    for(size_t i = 0; i <= kEncodeSteps; ++i) {
      const float l = float(i) / float(kEncodeSteps);
      const float x = !srgb ? l :
                      l <= kSrgbLinearEnd / kSrgbSlope ? l * kSrgbSlope :
                                                         (1.0f + kSrgbOffset) * std::pow(l, 1.0f / kSrgbExponent) - kSrgbOffset;
      encode[i] = std::byte(std::lround(std::clamp(x, 0.0f, 1.0f) * kByteMax));
    }
  }
  glm::vec3 light(const std::byte* texel) const {
    return {decode[size_t(texel[0])], decode[size_t(texel[1])], decode[size_t(texel[2])]};
  }
  std::byte byteOf(float linear) const {
    return encode[size_t(std::lround(std::clamp(linear, 0.0f, 1.0f) * float(kEncodeSteps)))];
  }
};

bool isRgba8(const scene::Image& image) {
  return !image.levels.empty() && (image.format == io::rgba8Format(true) || image.format == io::rgba8Format(false));
}
}  // namespace

void recolourImage(scene::Image& image, const Recolour& recolour, bool srgb) {
  if(!(recolour.strength > 0.0f) || !isRgba8(image))
    return;
  const Coding coding(srgb);
  // the mean over the first level at most kMeanWidth wide, each texel by its alpha
  size_t   meanLevel = 0;
  uint32_t width = image.width, height = image.height;
  while(meanLevel + 1 < image.levels.size() && width > kMeanWidth) {
    width  = std::max(width / 2, 1u);
    height = std::max(height / 2, 1u);
    ++meanLevel;
  }
  const std::vector<std::byte>& sampled = image.levels[meanLevel];
  glm::dvec3                    sum(0.0);
  double                        weight = 0.0;
  for(size_t t = 0; t + kRgba <= sampled.size(); t += kRgba) {
    const double alpha = double(sampled[t + kAlpha]) / kByteMax;
    if(alpha > 0.0) {
      sum += glm::dvec3(oklab(coding.light(&sampled[t]))) * alpha;
      weight += alpha;
    }
  }
  if(weight <= 0.0)
    return;  // nothing opaque to take a mean of
  const glm::vec3 mean   = glm::vec3(sum / weight);
  const glm::vec3 target = oklab(recolour.color);
  const float     gain   = std::clamp(target.x / std::max(mean.x, kLeastMean), kRecolourGainLeast, kRecolourGainMost);
  const float     share  = std::min(recolour.strength, 1.0f);
  for(std::vector<std::byte>& level : image.levels)
    for(size_t t = 0; t + kRgba <= level.size(); t += kRgba) {
      const glm::vec3 was    = coding.light(&level[t]);
      const glm::vec3 lab    = oklab(was);
      const float     light  = std::max(target.x + (lab.x - mean.x) * gain, 0.0f);
      const float     chroma = std::clamp(light / std::max(target.x, kLeastMean), 0.0f, kRecolourChromaMost);
      const glm::vec3 moved  = glm::clamp(linearOf({light, (target.y + (lab.y - mean.y) * kRecolourVariation) * chroma,
                                                    (target.z + (lab.z - mean.z) * kRecolourVariation) * chroma}),
                                          glm::vec3(0.0f), glm::vec3(1.0f));
      const glm::vec3 now    = was + (moved - was) * share;
      level[t]               = coding.byteOf(now.x);
      level[t + 1]           = coding.byteOf(now.y);
      level[t + 2]           = coding.byteOf(now.z);
    }
}

void recolourGradient(scene::Image& image, const Recolour& recolour) {
  if(!(recolour.strength > 0.0f) || !isRgba8(image))
    return;
  const Coding                  coding(true);
  const std::vector<std::byte>& first = image.levels.front();
  glm::vec3                     mean(0.0f);
  size_t                        count = 0;
  for(size_t t = 0; t + kRgba <= first.size(); t += kRgba, ++count)
    mean += coding.light(&first[t]);
  if(count == 0)
    return;
  mean /= float(count);
  const glm::vec3 scale = recolour.color / glm::max(mean, glm::vec3(kLeastMean));
  const float     share = std::min(recolour.strength, 1.0f);
  for(std::vector<std::byte>& level : image.levels)
    for(size_t t = 0; t + kRgba <= level.size(); t += kRgba) {
      const glm::vec3 was = coding.light(&level[t]);
      const glm::vec3 now = was + (was * scale - was) * share;
      level[t]            = coding.byteOf(now.x);
      level[t + 1]        = coding.byteOf(now.y);
      level[t + 2]        = coding.byteOf(now.z);
    }
}

glm::vec3 recolourFlat(const glm::vec3& color, const Recolour& recolour) {
  return glm::mix(color, recolour.color, std::clamp(recolour.strength, 0.0f, 1.0f));
}

}  // namespace fv::daz
