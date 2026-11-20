#pragma once

namespace fv::scene {

/// How the picture is developed from the light the camera takes in, as a scene file's `raster` block
/// gives it: the exposure, then a tone map that fits the light's range to the screen's.
struct Look {
  /// The tone maps drawn so far, of the app's (options.ts's ToneMap)
  enum class ToneMap {
    Neutral,  ///< Khronos PBR Neutral: a base colour comes out as it is, and only highlights are compressed
    Aces,     ///< ACES's film curve (Stephen Hill's fit), which rolls highlights off a channel at a time
  };

  static constexpr float kDefaultExposure = 1.0f;
  /// ACES takes the exposure over 0.6, as the app's tmExposure (fv_lighting.cpp) gives it the old
  /// renderer: three.js's ACES divides by 0.6 first, and the app's exposures date from when three
  /// drew them. The other tone maps take the exposure as it is.
  static constexpr float kAcesExposureScale = 1.0f / 0.6f;

  /// The app's default (options.ts, defaultRaster): Neutral keeps hues, where ACES's curve turns
  /// bright skin salmon as its red clips first
  ToneMap toneMap  = ToneMap::Neutral;
  float   exposure = kDefaultExposure;  ///< a multiplier on the light (the app's "simple" exposure)

  /// The light's multiplier as the tone map takes it: the exposure, scaled for ACES (kAcesExposureScale)
  constexpr float toneMapExposure() const {
    return toneMap == ToneMap::Aces ? exposure * kAcesExposureScale : exposure;
  }
};

}  // namespace fv::scene
