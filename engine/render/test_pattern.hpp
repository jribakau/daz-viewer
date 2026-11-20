#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace fv::render {

/// How long the test pattern's bar takes to cross the viewport once, in seconds.
inline constexpr double kTestPatternSweepSeconds = 2.0;

/// A rectangle of the test pattern in the viewport's pixels, filled with one colour.
struct PatternRect
{
  int32_t               x      = 0;
  int32_t               y      = 0;
  uint32_t              width  = 0;
  uint32_t              height = 0;
  std::array<float, 4>  color  = {};
};

/// The colour the test pattern's rectangles are drawn over.
inline constexpr std::array<float, 4> kTestPatternBackground = {0.08f, 0.09f, 0.11f, 1.0f};

/// The viewport's test pattern, Vulkan-free so a test can check it: a square in each corner (an
/// eighth of the shorter side, so a wrong swapchain size shows as a cut or misplaced square) and a
/// bar that sweeps left to right once every kTestPatternSweepSeconds (smooth motion, or a hitch when
/// frames are late). Every rectangle lies inside `width` x `height`; a zero size gives none.
std::vector<PatternRect> testPattern(uint32_t width, uint32_t height, double timeSeconds);

}  // namespace fv::render
