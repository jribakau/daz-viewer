#pragma once

#include "engine/render/render_settings.hpp"

#include <vulkan/vulkan_core.h>

#include <cstdint>
#include <optional>
#include <span>

namespace fv::render {

/// The display a window is on, as far as HDR goes (the old renderer's DisplayHdr, present_hdr.hpp)
struct DisplayHdr {
  bool  hdr          = false;  ///< Windows shows it in HDR (Settings › Display › Use HDR: its colour space BT.2100 PQ)
  float sdrWhiteNits = 0.0f;   ///< its SDR white level (Windows' SDR content brightness), nits; 0 unknown
  float peakNits     = 0.0f;   ///< its peak, as its EDID has it, nits; 0 unknown

  bool operator==(const DisplayHdr&) const = default;
};

/// How bright the HDR display shows the picture: SDR white, where the SDR picture's white goes, so its
/// midtones match the panels about it, and the display's peak, which the highlights rise toward
struct HdrLevels {
  float whiteNits = 0.0f;  ///< nits the SDR picture's white is shown at (the paper white)
  float peakNits  = 0.0f;  ///< nits the display's highlights reach, at least whiteNits

  /// The peak in SDR whites, at least 1: what the develop pass raises the picture's highlights toward
  float peak() const { return whiteNits > 0.0f && peakNits > whiteNits ? peakNits / whiteNits : 1.0f; }
  bool  operator==(const HdrLevels&) const = default;
};

/// SDR white taken when Windows doesn't say: its own default SDR white level on an HDR display
inline constexpr float kUnknownSdrWhiteNits = 200.0f;
/// The peak taken when the display's EDID gives none: an HDR10 display's usual mastering peak
inline constexpr float kUnknownPeakNits = 1000.0f;

/// The levels for `display`: `paperWhiteNits` and `peakNits` above 0 stand for its SDR white level and
/// its peak (the Render tab's Paper white and Peak); a peak below SDR white is taken as SDR white
HdrLevels hdrLevels(const DisplayHdr& display, uint32_t paperWhiteNits, uint32_t peakNits);

/// Windows' SDR white level (DISPLAYCONFIG_SDR_WHITE_LEVEL::SDRWhiteLevel) in nits: it counts in
/// thousandths of scRGB's 80 nits
float sdrWhiteNits(unsigned long sdrWhiteLevel);

/// The display the native window `hwnd` is on (the one nearest it), as Windows has it now: through DXGI's
/// outputs (their colour space and peak) and the display configuration (its SDR white level). Not HDR
/// where none of that can be read. Any thread; a few milliseconds.
DisplayHdr displayHdrOf(void* hwnd);

/// The swapchain's format and colour space that sends `signal`: scRGB's half floats in extended linear
/// sRGB, or HDR10's 10 bits in ST 2084
VkSurfaceFormatKHR hdrFormatOf(RenderSettings::HdrSignal signal);
/// The signal a swapchain of `colorSpace` sends; none for SDR's
std::optional<RenderSettings::HdrSignal> hdrSignalOf(VkColorSpaceKHR colorSpace);
/// The format to send `signal` in, of those a surface `offered`: its own where offered, else the other
/// signal's; none where neither is
std::optional<VkSurfaceFormatKHR> hdrFormatIn(std::span<const VkSurfaceFormatKHR> offered, RenderSettings::HdrSignal signal);
/// The format to send SDR in, of those a surface `offered`: 8-bit UNORM in sRGB's colour space (the
/// picture is sRGB-encoded already), as nvvk's swapchain picks it; else the first offered
VkSurfaceFormatKHR sdrFormatIn(std::span<const VkSurfaceFormatKHR> offered);

}  // namespace fv::render
