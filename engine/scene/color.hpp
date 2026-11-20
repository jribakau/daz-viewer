#pragma once

#include <glm/glm.hpp>

#include <cstdint>

namespace fv::scene {

/// A colour given as 8-bit sRGB in 0xrrggbb (a file's "#rrggbb"), linear (IEC 61966-2-1's decoding,
/// as the app's linearColor)
glm::vec3 linearFromSrgb(uint32_t rgb);

}  // namespace fv::scene
