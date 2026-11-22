#include "engine/render/display_hdr.hpp"

#include "engine/render/shaders/hdr_output.h"

#include <algorithm>
#include <cwchar>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#endif

namespace fv::render {

HdrLevels hdrLevels(const DisplayHdr& display, uint32_t paperWhiteNits, uint32_t peakNits) {
  const float white = paperWhiteNits > 0          ? float(paperWhiteNits) :
                      display.sdrWhiteNits > 0.0f ? display.sdrWhiteNits :
                                                    kUnknownSdrWhiteNits;
  const float peak  = peakNits > 0 ? float(peakNits) : display.peakNits > 0.0f ? display.peakNits : kUnknownPeakNits;
  return {.whiteNits = white, .peakNits = std::max(peak, white)};
}

float sdrWhiteNits(unsigned long sdrWhiteLevel) {
  return float(sdrWhiteLevel) / 1000.0f * shaderio::kScRgbNits;
}

VkSurfaceFormatKHR hdrFormatOf(RenderSettings::HdrSignal signal) {
  if(signal == RenderSettings::HdrSignal::Hdr10)
    return {VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT};
  return {VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT};
}

std::optional<RenderSettings::HdrSignal> hdrSignalOf(VkColorSpaceKHR colorSpace) {
  switch(colorSpace) {
    case VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT:
      return RenderSettings::HdrSignal::ScRgb;
    case VK_COLOR_SPACE_HDR10_ST2084_EXT:
      return RenderSettings::HdrSignal::Hdr10;
    default:
      return std::nullopt;
  }
}

std::optional<VkSurfaceFormatKHR> hdrFormatIn(std::span<const VkSurfaceFormatKHR> offered, RenderSettings::HdrSignal signal) {
  using Signal      = RenderSettings::HdrSignal;
  const auto offers = [&](VkSurfaceFormatKHR format) {
    return std::ranges::any_of(offered, [&](const VkSurfaceFormatKHR& f) {
      return f.format == format.format && f.colorSpace == format.colorSpace;
    });
  };
  for(const Signal choice : {signal, signal == Signal::ScRgb ? Signal::Hdr10 : Signal::ScRgb})
    if(offers(hdrFormatOf(choice)))
      return hdrFormatOf(choice);
  return std::nullopt;
}

VkSurfaceFormatKHR sdrFormatIn(std::span<const VkSurfaceFormatKHR> offered) {
  for(const VkFormat format : {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM})
    for(const VkSurfaceFormatKHR& f : offered)
      if(f.format == format && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        return f;
  for(const VkSurfaceFormatKHR& f : offered)
    if(f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
      return f;
  return offered.empty() ? VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR} : offered.front();
}

#ifdef _WIN32
namespace {
// Windows' SDR white level of the display GDI calls `gdiName` (MONITORINFOEX::szDevice, DXGI's DeviceName),
// nits; 0 when it can't be read (before Windows 10 1709, or a display that left)
float sdrWhiteNitsOf(const wchar_t* gdiName) {
  UINT32 pathCount = 0, modeCount = 0;
  if(GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS)
    return 0.0f;
  std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
  std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
  if(QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) != ERROR_SUCCESS)
    return 0.0f;
  for(UINT32 i = 0; i < pathCount; ++i) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
    source.header.type      = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    source.header.size      = sizeof(source);
    source.header.adapterId = paths[i].sourceInfo.adapterId;
    source.header.id        = paths[i].sourceInfo.id;
    if(DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || std::wcscmp(source.viewGdiDeviceName, gdiName) != 0)
      continue;
    DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
    white.header.type      = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
    white.header.size      = sizeof(white);
    white.header.adapterId = paths[i].targetInfo.adapterId;
    white.header.id        = paths[i].targetInfo.id;
    if(DisplayConfigGetDeviceInfo(&white.header) == ERROR_SUCCESS)
      return sdrWhiteNits(white.SDRWhiteLevel);
  }
  return 0.0f;
}
}  // namespace

DisplayHdr displayHdrOf(void* hwnd) {
  using Microsoft::WRL::ComPtr;
  const HMONITOR monitor = hwnd ? MonitorFromWindow(static_cast<HWND>(hwnd), MONITOR_DEFAULTTONEAREST) :
                                  MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
  // a factory sees the outputs as they were when it was made: the calling thread's is made again once
  // they change (a display turned to HDR, plugged in or out), as the old renderer's was
  thread_local ComPtr<IDXGIFactory1> factory;
  if(!factory || !factory->IsCurrent()) {
    factory.Reset();
    if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
      return {};
  }
  ComPtr<IDXGIAdapter1> adapter;
  for(UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
    ComPtr<IDXGIOutput> output;
    for(UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o) {
      ComPtr<IDXGIOutput6> output6;
      DXGI_OUTPUT_DESC1    desc{};
      if(FAILED(output.As(&output6)) || FAILED(output6->GetDesc1(&desc)) || desc.Monitor != monitor)
        continue;
      return {.hdr          = desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020,
              .sdrWhiteNits = sdrWhiteNitsOf(desc.DeviceName),
              .peakNits     = desc.MaxLuminance};
    }
  }
  return {};
}
#else
DisplayHdr displayHdrOf(void*) {
  return {};
}
#endif

}  // namespace fv::render
