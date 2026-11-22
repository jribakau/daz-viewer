#pragma once

#include "engine/render/display_mode.hpp"

#include <QColor>
#include <QString>

#include <cstdint>
#include <optional>
#include <vector>

namespace fv::app {

/// A swatch of a row of them, its label under it and what it stands for on hover (Exposure's bands)
struct LegendBand {
  QColor  color;
  QString label;
  QString tip;
};

/// A line of Display › Time's breakdown: what took the time, its share of the frame's, its cost
struct LegendRow {
  QString what;   ///< a prop's name, the background, the ground; whole on hover where it is cut short
  QString share;  ///< "38%"
  QString cost;   ///< "4.1×": its pixels' time against the frame's average pixel's
};

/// What a View › Display mode's legend shows (the old Display menu's, under its buttons): a ramp, a row of
/// bands, a note, Display › Time's breakdown, each with what it means on hover
struct DisplayLegendContent {
  std::vector<QColor>     ramp;        ///< a ramp's colours left to right; none: no ramp
  std::vector<QString>    rampLabels;  ///< spread under it, the first at its left and the last at its right
  QString                 rampTip;     ///< what it maps, on hover
  std::vector<LegendBand> bands;       ///< swatches in a row (Exposure's bands)
  std::optional<QColor>   noteSwatch;  ///< a swatch before the note (Facing's); none: the note alone
  QString                 note;
  std::vector<LegendRow>  table;  ///< Time's breakdown

  /// Whether it shows nothing but its title
  bool empty() const { return ramp.empty() && bands.empty() && note.isEmpty() && table.empty(); }
};

/// What a legend says depends on: the mode chosen and how the viewport draws it, the GPU, the settings
struct LegendFacts {
  render::DisplayMode    mode          = render::DisplayMode::Shaded;  ///< the mode chosen
  render::DisplayNote    note          = render::DisplayNote::None;    ///< what keeps it from being drawn as it says
  bool                   shaderClock   = true;  ///< the GPU has the device's clock: there is a Time view
  bool                   stillDenoiser = true;  ///< the Render tab's Denoise: Samples' map is made from its moments
  float                  keepDetail    = 0.0f;  ///< the Render tab's Keep detail, 0 to 1
  uint32_t               stillSamples  = 0;     ///< the Render tab's still samples: Samples' cap
  std::vector<LegendRow> time;                  ///< Time's breakdown, named, the largest share first
};

/// The legend of `facts`' mode: none for one that needs none (Shaded, Clay, Wire, Normals, Material,
/// Object), which shows its title alone
DisplayLegendContent legendContent(const LegendFacts& facts);

/// Display › Time's cost column's and share column's hover text
QString timeCostTip();
QString timeShareTip();

}  // namespace fv::app
