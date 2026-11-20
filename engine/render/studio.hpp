#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace fv::render {

/// The app's built-in studio image's size (studioImage): its width and height in pixels
inline constexpr uint32_t kStudioWidth  = 512;
inline constexpr uint32_t kStudioHeight = 256;

/// The app's built-in studio (studioImage, the three.js app's createStudioEnvironment): grey walls
/// lighter toward the ceiling, a darker floor, an overhead softbox and two panels, as a lat-long image
/// of RGBA rows from the top, read as nvpro_core2's getSphericalUv reads one.
std::vector<glm::vec4> studioImage(uint32_t width = kStudioWidth, uint32_t height = kStudioHeight);

/// The background's blur, as a share (0 to 1) of an environment image's mip levels, for the app's
/// blurriness (scene::Environment::blur) and an image of `width` x `height` (the app's hdrBlur)
float environmentBlur(float blurriness, uint32_t width, uint32_t height);

}  // namespace fv::render
