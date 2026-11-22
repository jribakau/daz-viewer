#include "engine/render/display_mode.hpp"

#include "engine/render/shaders/shader_io.h"

#include <algorithm>

namespace fv::render {

namespace {
// A mode as the settings and the menu name it, and how the passes draw it
struct ModeFacts {
  std::string_view key;
  std::string_view name;
  uint32_t         path;
  uint32_t         develop;
  bool             checks;  // a view that checks the scene: the old menu's second row
};

const ModeFacts& factsOf(DisplayMode mode) {
  using namespace shaderio;
  static const std::array<ModeFacts, size_t(DisplayMode::Count)> facts = {{
      {"shaded", "Shaded", kDisplayShaded, kDevelopPicture, false},
      {"clay", "Clay", kDisplayClay, kDevelopPicture, false},
      {"wireframe", "Wire", kDisplayWire, kDevelopPicture, false},
      {"normals", "Normals", kDisplayNormals, kDevelopFlat, false},
      {"exposure", "Exposure", kDisplayShaded, kDevelopExposure, false},
      {"material", "Material", kDisplayMaterial, kDevelopFlat, true},
      {"object", "Object", kDisplayObject, kDevelopFlat, true},
      {"density", "Density", kDisplayDensity, kDevelopFlat, true},
      {"facing", "Facing", kDisplayFacing, kDevelopFlat, true},
      {"time", "Time", kDisplayTime, kDevelopFlat, true},
      {"samples", "Samples", kDisplayShaded, kDevelopSamples, true},
  }};
  return facts[std::min(size_t(mode), facts.size() - 1)];
}
}  // namespace

std::string_view displayKey(DisplayMode mode) {
  return factsOf(mode).key;
}

std::optional<DisplayMode> displayModeOf(std::string_view key) {
  for(const DisplayMode mode : kDisplayModes)
    if(factsOf(mode).key == key)
      return mode;
  return std::nullopt;
}

std::string_view displayName(DisplayMode mode) {
  return factsOf(mode).name;
}

bool checksScene(DisplayMode mode) {
  return factsOf(mode).checks;
}

uint32_t pathView(DisplayMode mode) {
  return factsOf(mode).path;
}

uint32_t developView(DisplayMode mode) {
  return factsOf(mode).develop;
}

bool showsLight(DisplayMode mode) {
  return factsOf(mode).develop != shaderio::kDevelopFlat;
}

bool keepsStill(DisplayMode from, DisplayMode to) {
  return pathView(from) == pathView(to);
}

uint32_t stillSamplesIn(DisplayMode mode, uint32_t stillSamples) {
  return showsLight(mode) ? stillSamples : std::min(stillSamples, kFlatStillSamples);
}

bool tracesExposure(DisplayMode mode) {
  // Time's misses are timed as its hits are: a colour of their time, not the background's
  return pathView(mode) == shaderio::kDisplayWire || (!showsLight(mode) && mode != DisplayMode::Time);
}

DisplayNote displayNoteOf(const DisplayState& state) {
  switch(state.set) {
    case DisplayMode::Time:
      if(state.timeStarted)
        return DisplayNote::None;
      return state.timeFailed ? DisplayNote::TimeFailed : DisplayNote::TimeStarting;
    case DisplayMode::Samples:
      if(state.samplesMapped)
        return DisplayNote::None;
      if(state.moving)
        return DisplayNote::SamplesMoving;
      return state.denoiserStarting ? DisplayNote::SamplesStarting : DisplayNote::SamplesOff;
    default:
      return DisplayNote::None;
  }
}

}  // namespace fv::render
