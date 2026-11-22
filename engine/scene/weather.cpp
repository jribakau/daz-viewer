#include "engine/scene/weather.hpp"

#include <algorithm>
#include <cmath>

namespace fv::scene {

SkinRain SkinRain::clamped() const {
  const auto fix = [](float v, float lo, float hi, float otherwise) {
    return std::isfinite(v) ? std::clamp(v, lo, hi) : otherwise;
  };
  SkinRain held = *this;
  held.amount   = fix(amount, kLeastAmount, kMostAmount, kDefaultAmount);
  held.timeS    = fix(timeS, kLeastTimeS, kMostTimeS, kDefaultTimeS);
  held.driedS   = fix(driedS, 0.0f, kMostDriedS, 0.0f);
  return held;
}

}  // namespace fv::scene
