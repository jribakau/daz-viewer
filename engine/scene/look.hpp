#pragma once

namespace fv::scene {

/// How the picture is developed from the light the camera takes in, as a scene file's `raster` block
/// gives it. The tone map is ACES, the only one drawn so far.
struct Look {
  static constexpr float kDefaultExposure = 1.0f;

  float exposure = kDefaultExposure;  ///< a multiplier on the light (the app's "simple" exposure)
};

}  // namespace fv::scene
