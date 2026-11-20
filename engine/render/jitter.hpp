#pragma once

#include <glm/glm.hpp>

#include <cstdint>

namespace fv::render {

/// The radical inverse of `index` in `base` (van der Corput): its digits mirrored about the point, so
/// 1, 2, 3, 4... in base 2 give 1/2, 1/4, 3/4, 1/8...
inline float radicalInverse(uint32_t index, uint32_t base) {
  const float inverse = 1.0f / float(base);
  float       scale   = inverse;
  float       result  = 0.0f;
  for(; index > 0; index /= base) {
    result += float(index % base) * scale;
    scale *= inverse;
  }
  return result;
}

/// Where a DLSS frame's ray goes in its pixel, from the pixel's centre (-0.5 to 0.5): the Halton
/// sequence in bases 2 and 3 (the old renderer's dlssJitter). It never repeats, and any 2^a * 3^b
/// frames in a row put one sample in each cell of a 2^a by 3^b grid over the pixel.
inline glm::vec2 dlssJitter(uint32_t frame) {
  return glm::vec2(radicalInverse(frame, 2), radicalInverse(frame, 3)) - 0.5f;
}

}  // namespace fv::render
