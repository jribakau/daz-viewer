#pragma once

#include "engine/render/memory_budget.hpp"

#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fv::render {

/// The largest side a picture rendered at a size of its own takes (Viewport::setPictureSize): the old
/// app's export's, as its renderer took it. A larger one is made smaller whole (pictureWithin), so its
/// shape, and so its framing, are kept.
inline constexpr uint32_t kMostPictureSide = 8192;
/// And the smallest: the old renderer's, below which its passes had nothing to work with
inline constexpr uint32_t kLeastPictureSide = 16;

/// The most pixels one dispatch of the path tracer traces: a 4K display's picture, which a frame traces
/// whole. A sample of a larger picture is traced a band of rows a dispatch, as many bands a frame as
/// fit its share of the display's frame (StillPace), so no submission runs long however large the
/// picture (a long one stalls the window, and past the driver's timeout loses the device).
inline constexpr uint64_t kMostDispatchPixels = uint64_t(3840) * 2160;
/// What a band's rows are a whole number of: the path tracer's work group's height (path_trace.slang's
/// numthreads), so a band's dispatch, rounded up to whole groups, ends where the next band begins. Rows
/// traced twice in a sample would weigh that sample twice in their mean, and in the denoiser's guides.
inline constexpr uint32_t kBandRowStep = 16;

/// The share of the GPU's memory left to this process that a picture's images may take more than what
/// they take now (the old app's export's nine tenths): the rest is the room its networks (NGX's, made
/// at its size) and a readback's copy need beside them
inline constexpr double kPictureMemoryShare = 0.9;

/// A picture `width` x `height` as the renderer can make it: one past kMostPictureSide on a side made
/// smaller whole, so it keeps its shape, and neither side below kLeastPictureSide (the old app's
/// exportSize)
inline VkExtent2D pictureWithin(uint32_t width, uint32_t height) {
  const double scale = std::min(1.0, double(kMostPictureSide) / double(std::max({width, height, 1u})));
  const auto side = [scale](uint32_t n) { return std::max(kLeastPictureSide, uint32_t(std::lround(double(n) * scale))); };
  return {side(width), side(height)};
}

/// How many rows of a picture `extent` big one dispatch of the path tracer traces: every row while the
/// picture is at most `mostPixels`, else as many whole kBandRowStep as hold that many pixels (one step at
/// least)
inline uint32_t bandRows(VkExtent2D extent, uint64_t mostPixels = kMostDispatchPixels) {
  if(extent.width == 0 || uint64_t(extent.width) * extent.height <= mostPixels)
    return std::max(extent.height, 1u);
  const uint64_t rows = std::max<uint64_t>(mostPixels / extent.width / kBandRowStep * kBandRowStep, kBandRowStep);
  return uint32_t(std::min<uint64_t>(rows, extent.height));
}

/// How many bands of bandRows' rows a picture `extent` big is traced in, a sample
inline uint32_t bandCount(VkExtent2D extent, uint64_t mostPixels = kMostDispatchPixels) {
  const uint32_t rows = bandRows(extent, mostPixels);
  return std::max(1u, (extent.height + rows - 1) / rows);
}

/// Where a picture `picture` big is shown in a window `window` big: as large as fits, its shape kept,
/// centred, the rest of the window bare (a picture rendered at a size of its own, shown as it refines)
inline VkRect2D fitInside(VkExtent2D picture, VkExtent2D window) {
  if(picture.width == 0 || picture.height == 0 || window.width == 0 || window.height == 0)
    return {};
  const double scale = std::min(double(window.width) / double(picture.width), double(window.height) / double(picture.height));
  const auto width  = std::clamp(uint32_t(std::lround(double(picture.width) * scale)), 1u, window.width);
  const auto height = std::clamp(uint32_t(std::lround(double(picture.height) * scale)), 1u, window.height);
  return {{int32_t((window.width - width) / 2), int32_t((window.height - height) / 2)}, {width, height}};
}

/// What making a picture's images at a new size asks of the GPU's memory, bytes, and whether it has it
struct PictureRoom {
  uint64_t more      = 0;  ///< what they take at the new size past what they take now (none when less)
  uint64_t available = 0;  ///< what is left for this process (MemoryBudget::available)
  bool     fits      = true;
};

/// Whether pictures whose images take `wanted` bytes can be made in place of those taking `now`, with
/// `budget` left to this process: the new ones are made once the old are freed, and may take
/// kPictureMemoryShare of what is left more than those did (the scene build's check, roomForBuild, for
/// the frame's images)
inline PictureRoom roomForPicture(uint64_t wanted, uint64_t now, const MemoryBudget& budget) {
  PictureRoom room{.more = wanted > now ? wanted - now : 0, .available = budget.available()};
  room.fits = double(room.more) <= double(room.available) * kPictureMemoryShare;
  return room;
}

}  // namespace fv::render
