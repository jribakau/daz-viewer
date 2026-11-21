#pragma once

namespace fv::scene {

/// How the picture is developed from the light the camera takes in, as a scene file's `raster` block
/// gives it: a lens's glow round bright light (bloom) and its regions' levels evened (local exposure),
/// the exposure and white balance, a tone map that fits the light's range to the screen's, and the
/// grade after it (the old renderer's nvshaders tone mapper's: contrast, saturation, vibrance,
/// vignette). Each default leaves the picture as it is.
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
  /// The white balance that leaves the light's colours as they are: D65, the renderer's white
  static constexpr float kNeutralWhiteBalanceK = 6500.0f;
  /// The white balances the renderer takes, kelvin (the old renderer's range): a candle's to a blue
  /// sky's; past them the colour correction runs off the Planckian locus's fit
  static constexpr float kMinWhiteBalanceK = 2000.0f;
  static constexpr float kMaxWhiteBalanceK = 15000.0f;
  /// The tint's reach either way, as Δuv off the locus (the old renderer's): a fluorescent tube's
  /// green is about 0.01
  static constexpr float kMaxTint = 0.03f;
  /// The most of each pixel's light bloom spreads into its glow (the old renderer's bloomShare range):
  /// past a quarter, the frame is a haze
  static constexpr float kMostBloom = 0.25f;

  /// The app's default (options.ts, defaultRaster): Neutral keeps hues, where ACES's curve turns
  /// bright skin salmon as its red clips first
  ToneMap toneMap        = ToneMap::Neutral;
  float   exposure       = kDefaultExposure;       ///< a multiplier on the light (the app's "simple" exposure)
  float   whiteBalanceK  = kNeutralWhiteBalanceK;  ///< the colour of light the camera takes for white, kelvin
  float   tint           = 0.0f;                   ///< green (-) to magenta (+) across the white balance, Δuv
  float   contrast       = 1.0f;                   ///< about mid grey, after the tone map: 1 as it is
  float   saturation     = 1.0f;                   ///< 0 black and white, 1 as it is, 2 twice as colourful
  float   vibrance       = 0.0f;  ///< more (+) or less (-) colour for muted colours than for strong ones, -1 to 1
  float   vignette       = 0.0f;  ///< how much the frame's corners darken: 0 none, 1 to black (less brightens them)
  float   bloom          = 0.0f;  ///< the share of each pixel's light a lens's glow takes: 0 none, to kMostBloom
  float   bloomStar      = 0.0f;  ///< of the glow, the share drawn as spikes across the aperture's blades: 0 to 1
  float   liftShadows    = 0.0f;  ///< local exposure: dark regions brought up toward mid grey, 0 none to 1
  float   holdHighlights = 0.0f;  ///< and bright regions brought down, 0 none to 1

  /// The light's multiplier as the tone map takes it: the exposure, scaled for ACES (kAcesExposureScale)
  constexpr float toneMapExposure() const {
    return toneMap == ToneMap::Aces ? exposure * kAcesExposureScale : exposure;
  }

  bool operator==(const Look&) const = default;
};

}  // namespace fv::scene
