#include "engine/scene/light_mix.hpp"

#include <algorithm>
#include <cmath>

namespace fv::scene {

namespace {
// Tanner Helland's fit of a black body's colour (the old app's kelvinToHex), in hundreds of kelvin: each
// channel's curve and where it changes. Worked in doubles, as the old app's JavaScript did, so a
// channel rounds as it did there.
constexpr double kHundred      = 100.0;
constexpr double kRedBlueKnee  = 66.0;  // under it red is full and blue grows; over it the other way
constexpr double kBlueLeast    = 19.0;  // under it there is no blue
constexpr double kRedScale     = 329.698727446;
constexpr double kRedPower     = -0.1332047592;
constexpr double kGreenLogMul  = 99.4708025861;
constexpr double kGreenLogAdd  = -161.1195681661;
constexpr double kGreenScale   = 288.1221695283;
constexpr double kGreenPower   = -0.0755148492;
constexpr double kBlueLogMul   = 138.5177312231;
constexpr double kBlueLogAdd   = -305.0447927307;
constexpr double kBlueLogShift = 10.0;
constexpr double kKneeShift    = 60.0;
constexpr double kFull         = 255.0;
constexpr int    kRedShift     = 16;
constexpr int    kGreenShift   = 8;

uint32_t channel(double value) {
  return uint32_t(std::lround(std::clamp(value, 0.0, kFull)));
}
}  // namespace

glm::vec3 MixLevel::gain() const {
  return on ? tint * std::exp2(std::clamp(stops, -kMostStops, kMostStops)) : glm::vec3(0.0f);
}

bool LightMix::neutral() const {
  return std::ranges::all_of(levels, &MixLevel::neutral);
}

bool LightMix::sameInScene(const LightMix& other) const {
  for(size_t group = size_t(Group::Glow); group < kGroups; ++group)
    if(!(levels[group] == other.levels[group]))
      return false;
  return true;
}

uint32_t kelvinSrgb(float kelvin) {
  const double t = std::clamp(double(kelvin), double(kLeastKelvin), double(kMostKelvin)) / kHundred;
  const double r = t <= kRedBlueKnee ? kFull : kRedScale * std::pow(t - kKneeShift, kRedPower);
  const double g = t <= kRedBlueKnee ? kGreenLogMul * std::log(t) + kGreenLogAdd :
                                       kGreenScale * std::pow(t - kKneeShift, kGreenPower);
  const double b = t >= kRedBlueKnee ? kFull :
                   t <= kBlueLeast   ? 0.0 :
                                       kBlueLogMul * std::log(t - kBlueLogShift) + kBlueLogAdd;
  return (channel(r) << kRedShift) | (channel(g) << kGreenShift) | channel(b);
}

}  // namespace fv::scene
