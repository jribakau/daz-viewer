#pragma once

#include <glm/glm.hpp>

#include <cstdint>

namespace fv::scene {

/// A colour given as 8-bit sRGB in 0xrrggbb (a file's "#rrggbb"), linear (IEC 61966-2-1's decoding,
/// as the app's linearColor)
glm::vec3 linearFromSrgb(uint32_t rgb);
/// A linear colour as 8-bit sRGB in 0xrrggbb (its encoding, to the nearest), each channel taken within
/// 0 to 1: what a colour picker shows. An 8-bit colour comes back through linearFromSrgb as it was.
uint32_t srgbFromLinear(glm::vec3 linear);

/// Three 8-bit channels as 0xrrggbb, each taken within 0 to 255
uint32_t packRgb8(uint32_t red, uint32_t green, uint32_t blue);
/// The channels of 0xrrggbb as they are stored, 0 to 1 each, not decoded: an sRGB-encoded colour as a
/// picture holds it
glm::vec3 srgbChannels(uint32_t rgb);

}  // namespace fv::scene
