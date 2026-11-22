#pragma once

#include "engine/core/frame_pacer.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>

namespace fv::render {

/// How the renderer draws: the user's choices, which the app keeps between runs and gives the
/// viewport whole (Viewport::setSettings). Each change takes effect from the next frame; one that
/// changes what the still's samples hold starts the still over (restartsStill), and one of the moving
/// view's network makes it again (remakesMovingNetwork). The rest apply as they are.
struct RenderSettings {
  /// How much of the view's width and height the moving view traces before Ray Reconstruction
  /// upscales it (NGX's modes)
  enum class DlssMode : uint8_t {
    Dlaa,              ///< all of it
    Quality,           ///< about two thirds
    Balanced,          ///< about 58%
    Performance,       ///< half
    UltraPerformance,  ///< a third
  };
  /// The moving view's network (NGX's presets that work for Ray Reconstruction)
  enum class DlssPreset : uint8_t {
    Default,  ///< NGX's own: F, DLSS 4.5's RR2
    E,        ///< the later transformer model, lighter than F
    D,        ///< the earlier transformer model
  };
  /// How bright one bounce's light may come into a still's sample (the firefly clamp), in the scene's
  /// light before the exposure; light that comes straight from a light is never cut
  enum class BounceClamp : uint8_t {
    Tight,   ///< the moving view's level
    Normal,  ///< the old renderer's still clamp
    Loose,   ///< four times that
    Off,
  };
  /// How an HDR display is sent the picture (the swapchain's colour space)
  enum class HdrSignal : uint8_t {
    ScRgb,  ///< linear half floats, 1 at 80 nits, which Windows' compositor maps to the display (the old renderer's)
    Hdr10,  ///< 10 bits through SMPTE ST 2084's PQ curve, BT.2020's primaries: what the display itself takes
  };

  /// The most bounces a path may take
  static constexpr uint32_t kMostBounces = 64;
  /// The most samples a still may take: a day's refining at a few ms a sample is far past what a
  /// denoised still shows any change at
  static constexpr uint32_t kMostStillSamples = 16384;
  /// Keep detail's noise at 1: the old app's KEEP_DETAIL_NOISE (still_keep.h's noise in displayed
  /// brightness below which a pixel is shown as its samples have it)
  static constexpr float kKeepDetailFullNoise = 0.05f;
  /// The bounce clamps' levels (BounceClamp), in the scene's light: Normal is the old renderer's
  /// still clamp at exposure 1 (fv_lighting.cpp, kFireflyClampStill); Tight its moving view's
  static constexpr float kClampTight  = 16.0f;
  static constexpr float kClampNormal = 64.0f;
  static constexpr float kClampLoose  = 256.0f;
  /// HDR's paper white, nits, when set rather than Windows' (0): from scRGB's own white to past where
  /// Windows' SDR content brightness slider ends (480)
  static constexpr uint32_t kMinPaperWhite = 80;
  static constexpr uint32_t kMaxPaperWhite = 500;
  /// HDR's peak, nits, when set rather than the display's (0): PQ's whole range (the old renderer's
  /// presentHdrPeak's), from a dim HDR400 panel's
  static constexpr uint32_t kMinHdrPeak = 400;
  static constexpr uint32_t kMaxHdrPeak = 10000;

  // the moving view
  bool       rayReconstruction = true;  ///< DLSS Ray Reconstruction draws it; off, the path tracer does
  DlssMode   dlssMode          = DlssMode::Quality;
  DlssPreset dlssPreset        = DlssPreset::Default;
  uint32_t   movingBounces     = 8;     ///< its bounce limit, when below maxBounces; 0: maxBounces
  bool       steadyFarLeaves   = true;  ///< a far cut-out's texels held a pixel across (cutout_cell.h)
  // the still
  uint32_t    stillSamples  = 500;  ///< the samples a pixel takes before the still stops
  uint32_t    maxBounces    = 32;   ///< the still's bounce limit, and the moving view's at most
  bool        stillDenoiser = true;
  float       keepDetail    = 0.4f;  ///< 0 to 1, of kKeepDetailFullNoise: 0 is fully denoised
  BounceClamp bounceClamp   = BounceClamp::Normal;
  // the scene
  /// Strand hair a scene file has dForce on for settles under gravity as frames go by (StrandSettlePass);
  /// off, it is drawn as it was styled
  bool settleHair = true;
  /// The hair is drawn as it settles (its live hair: a share of its strands, wider, drawn and built anew
  /// every frame, at the pace of the frames), not settled out of sight in a few frames; off, where a hair
  /// has none (GpuScene::settlesLive) or where nobody watches the frames (Renderer::setStillOnly,
  /// setUnwatched), it shows as styled until it has settled. Taken as a settle starts. An experiment.
  bool liveHair = false;
  // the display
  bool     vsync      = true;  ///< frames at the display's refresh; off, as fast as they are drawn
  uint32_t frameLimit = 0;     ///< frames a second at most (core::FramePacer's range); 0: no limit
  /// On a display Windows shows in HDR, the picture in HDR: its highlights above SDR white, up to the
  /// display's peak (the old app's hdrDisplay, on as it was there). Off, SDR, as on any display; on, SDR
  /// still on a display that isn't in HDR; saved images are SDR either way
  bool      hdrDisplay    = true;
  HdrSignal hdrSignal     = HdrSignal::ScRgb;  ///< how the HDR display is sent the picture
  uint32_t  hdrPaperWhite = 0;                 ///< nits SDR white is shown at; 0: Windows' SDR content brightness
  uint32_t  hdrPeak       = 0;                 ///< nits the display's highlights reach; 0: as the display reports it
  /// A planet's grass shades itself in the sun, its blades casting shadows (the old app's planetGrassShadows,
  /// off as there: a blade's shadow rays crossing the blades round it were much of a meadow's frame, for a
  /// shade the bounces still give; the trees' shadows fall on it either way). The World tab's.
  bool grassShadows = false;
  // for measuring
  bool shadowRoulette = true;   ///< a light sample's shadow ray only as often as it can matter
  bool keepDrawing    = false;  ///< moving frames on a view that stands, so its frame rate reads

  bool operator==(const RenderSettings&) const = default;

  /// These, with what is out of range brought into it (settings saved by hand, or by another version)
  RenderSettings sanitized() const {
    RenderSettings s = *this;
    s.maxBounces     = std::clamp(maxBounces, 1u, kMostBounces);
    s.movingBounces  = std::min(movingBounces, kMostBounces);
    s.stillSamples   = std::clamp(stillSamples, 1u, kMostStillSamples);
    s.keepDetail     = keepDetail >= 0.0f ? std::min(keepDetail, 1.0f) : 0.0f;  // NaN too
    s.frameLimit = frameLimit == 0 ? 0 : std::clamp(frameLimit, core::FramePacer::kMinLimit, core::FramePacer::kMaxLimit);
    if(dlssMode > DlssMode::UltraPerformance)
      s.dlssMode = DlssMode::Quality;
    if(dlssPreset > DlssPreset::D)
      s.dlssPreset = DlssPreset::Default;
    if(bounceClamp > BounceClamp::Off)
      s.bounceClamp = BounceClamp::Normal;
    if(hdrSignal > HdrSignal::Hdr10)
      s.hdrSignal = HdrSignal::ScRgb;
    s.hdrPaperWhite = hdrPaperWhite == 0 ? 0 : std::clamp(hdrPaperWhite, kMinPaperWhite, kMaxPaperWhite);
    s.hdrPeak       = hdrPeak == 0 ? 0 : std::clamp(hdrPeak, kMinHdrPeak, kMaxHdrPeak);
    return s;
  }

  /// The moving view's bounce limit
  uint32_t movingBounceLimit() const { return movingBounces == 0 ? maxBounces : std::min(movingBounces, maxBounces); }
  /// The still's bounce clamp, in the scene's light; infinite when off
  float bounceClampLevel() const {
    switch(bounceClamp) {
      case BounceClamp::Tight:
        return kClampTight;
      case BounceClamp::Loose:
        return kClampLoose;
      case BounceClamp::Off:
        return std::numeric_limits<float>::infinity();
      case BounceClamp::Normal:
      default:
        return kClampNormal;
    }
  }
  /// Keep detail's noise in displayed brightness (still_keep.h); 0: nothing kept
  float keepDetailNoise() const { return keepDetail * kKeepDetailFullNoise; }

  /// Whether going from `from` to `to` changes what a still's samples hold, so it starts over
  static bool restartsStill(const RenderSettings& from, const RenderSettings& to) {
    return from.maxBounces != to.maxBounces || from.bounceClamp != to.bounceClamp
           || from.shadowRoulette != to.shadowRoulette || from.grassShadows != to.grassShadows;
  }
  /// Whether going from `from` to `to` changes the moving view's network, so it is made again
  static bool remakesMovingNetwork(const RenderSettings& from, const RenderSettings& to) {
    return from.dlssMode != to.dlssMode || from.dlssPreset != to.dlssPreset;
  }
};

}  // namespace fv::render
