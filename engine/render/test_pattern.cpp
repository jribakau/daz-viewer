#include "engine/render/test_pattern.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace fv::render {

namespace {
constexpr std::array<float, 4> kCornerColor   = {0.85f, 0.55f, 0.15f, 1.0f};
constexpr std::array<float, 4> kBarColor      = {0.25f, 0.65f, 0.95f, 1.0f};
constexpr uint32_t             kCornerDivisor = 8;   // a corner square is the shorter side over this
constexpr uint32_t             kBarDivisor    = 24;  // the bar's width is the viewport's width over this
}  // namespace

std::vector<PatternRect> testPattern(uint32_t width, uint32_t height, double timeSeconds) {
  std::vector<PatternRect> rects;
  if(width == 0 || height == 0)
    return rects;

  const uint32_t side = std::max(1u, std::min(width, height) / kCornerDivisor);
  const auto     x1   = int32_t(width - side);
  const auto     y1   = int32_t(height - side);
  for(const auto& [x, y] : {std::pair{0, 0}, std::pair{x1, 0}, std::pair{0, y1}, std::pair{x1, y1}})
    rects.push_back({.x = x, .y = y, .width = side, .height = side, .color = kCornerColor});

  // the bar's left edge runs from the left border to where it touches the right one
  const uint32_t barWidth = std::max(1u, width / kBarDivisor);
  const double   phase    = std::fmod(std::max(0.0, timeSeconds), kTestPatternSweepSeconds) / kTestPatternSweepSeconds;
  const auto     barX     = int32_t(std::floor(phase * double(width - barWidth)));
  rects.push_back({.x = barX, .y = 0, .width = barWidth, .height = height, .color = kBarColor});
  return rects;
}

}  // namespace fv::render
