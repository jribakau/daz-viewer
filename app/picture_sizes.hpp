#pragma once

#include <QDateTime>
#include <QSize>
#include <QString>

#include <cstddef>
#include <cstdint>
#include <optional>

namespace fv::app {

/// A size File › Render Image offers (the old app's export's presets): none across for the view's own
struct SizePreset {
  const char* label;
  uint32_t    width  = 0;
  uint32_t    height = 0;

  /// Whether it is the view's own size, whatever that is
  bool view() const { return width == 0 || height == 0; }
};

/// The sizes offered, the view's first (the old app's ExportDialog's PRESETS)
inline constexpr SizePreset kSizePresets[] = {
    {"Viewport size"},
    {"HD 1280 × 720", 1280, 720},
    {"Full HD 1920 × 1080", 1920, 1080},
    {"QHD 2560 × 1440", 2560, 1440},
    {"4K 3840 × 2160", 3840, 2160},
    {"Square 2048 × 2048", 2048, 2048},
    {"Portrait 4:5 1080 × 1350", 1080, 1350},
    {"Story 9:16 1080 × 1920", 1080, 1920},
    {"Poster 2:3 3000 × 4500", 3000, 4500},
};

/// A picture of the view's size in the frame guide's shape, `frameAspect` (width over height; 0 for none:
/// the view's own): the frame as it lies in the view, scaled so its larger side is the view's larger side
/// (the old app's framedSize)
QSize framedSize(QSize view, float frameAspect);

/// The preset that is `size`: the view's when `viewSize`, else the one of its width and height; none
/// for a size of the user's own (the old app's Custom)
std::optional<size_t> presetOf(QSize size, bool viewSize);

/// `size` with its width typed as `width`, its height following when `locked` so the shape stays (the old
/// app's setWidth): neither side below render::kLeastPictureSide; a width that isn't one (none, or less)
/// leaves it as it is
QSize withWidth(QSize size, int width, bool locked);
/// The same for a height typed (the old app's setHeight)
QSize withHeight(QSize size, int height, bool locked);

/// What a picture's file is called by default (the old app's export's): what it shows (`shows`: the
/// selected prop's name, else the document's, its extension off and what a file name can't hold
/// replaced; "render" for none), its size and when it was made, so one never stands in for the last
QString pictureFileName(const QString& shows, QSize size, const QDateTime& when, const QString& extension);

}  // namespace fv::app
