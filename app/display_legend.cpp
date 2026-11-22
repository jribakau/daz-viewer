#include "app/display_legend.hpp"

#include "engine/render/shaders/display_modes.h"
#include "engine/render/shaders/still_keep.h"

#include <QCoreApplication>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace fv::app {

namespace {
using render::DisplayMode;
using render::DisplayNote;
namespace io = render::shaderio;

// The legend's words, translated in DisplayLegend's context
struct Text {
  Q_DECLARE_TR_FUNCTIONS(DisplayLegend)
};

constexpr int    kRampSteps  = 64;     // the ramp's colours across: smooth at the legend's width
constexpr double kChannelMax = 255.0;  // a colour's channel at its fullest, as Qt takes it
constexpr int    kPercent    = 100;    // a share as a percentage

// --- the views' scales, as the shaders draw them (display_modes.h)
// Density: half a millimetre to half a metre, a stop a tenth of the ramp (the old menu's DENSITY_STOPS)
const char* const kDensityStops[] = {"½ mm", "5 mm", "5 cm", "50 cm"};
// Time: an eighth of the frame's average pixel to eight times it (the old menu's TIME_STOPS)
const char* const kTimeStops[] = {"⅛×", "½×", "2×", "8×"};

// A display value (sRGB-encoded, 0 to 1) as Qt's colour
QColor colorOf(glm::vec3 encoded) {
  const auto channel = [](float c) { return int(std::lround(std::clamp(double(c), 0.0, 1.0) * kChannelMax)); };
  return QColor(channel(encoded.x), channel(encoded.y), channel(encoded.z));
}

// Viridis across the ramp, as the shaders' viridis gives it
std::vector<QColor> viridisRamp() {
  std::vector<QColor> ramp;
  for(int i = 0; i < kRampSteps; ++i)
    ramp.push_back(colorOf(io::viridis(float(i) / float(kRampSteps - 1))));
  return ramp;
}

// Exposure's bands, crushed to clipped, each with what it stands for (the old app's exposureView.ts)
std::vector<LegendBand> exposureBands() {
  std::vector<LegendBand> bands;
  bands.push_back({colorOf(io::kCrushedColor), Text::tr("Crush"), Text::tr("The picture crushes here: black in every channel")});
  const int middle = io::kFalseColorBands / 2;
  for(int band = 0; band < io::kFalseColorBands; ++band) {
    const int stop  = band - middle;
    QString   label = stop > 0 ? QStringLiteral("+%1").arg(stop) : QString::number(stop);
    QString   tip;
    if(stop == 0)
      tip = Text::tr("Middle grey (%1%), within half a stop").arg(std::lround(io::kMidGrey * kPercent));
    else {
      const int     stops = std::abs(stop);
      const QString side  = stop > 0 ? Text::tr("over") : Text::tr("under");
      tip = stops == 1 ? Text::tr("1 stop %1 middle grey").arg(side) : Text::tr("%1 stops %2 middle grey").arg(stops).arg(side);
      if(band == 0)
        tip += Text::tr(" and below");
      else if(band + 1 == io::kFalseColorBands)
        tip += Text::tr(" and above");
    }
    bands.push_back({colorOf(io::exposureBandColor(band)), std::move(label), std::move(tip)});
  }
  bands.push_back({colorOf(io::kClippedColor), Text::tr("Clip"), Text::tr("The picture clips here: a channel at its top")});
  return bands;
}

void addTime(DisplayLegendContent& content, const LegendFacts& facts) {
  if(!facts.shaderClock) {
    content.note = Text::tr("This GPU's driver has no shader clock, so there is no Time view.");
    return;
  }
  if(facts.note == DisplayNote::TimeStarting) {
    content.note = Text::tr("Making the Time view's shader: the picture is shaded meanwhile.");
    return;
  }
  if(facts.note == DisplayNote::TimeFailed) {
    content.note = Text::tr(
        "The Time view's shader couldn't be made (the log says why), so the picture is shaded. Choose "
        "View › Display › Time again to try once more.");
    return;
  }
  content.ramp    = viridisRamp();
  content.rampTip = Text::tr("GPU time a pixel, against the frame's average: violet less, yellow more");
  for(const char* stop : kTimeStops)
    content.rampLabels.push_back(QString::fromUtf8(stop));
  content.table = facts.time;
}

void addSamples(DisplayLegendContent& content, const LegendFacts& facts) {
  const int least = io::kStillKeepMinSamples;
  if(!facts.stillDenoiser) {
    content.note = Text::tr("The map is made from the still denoiser's guides: turn on Denoise in the Render tab to see it.");
    return;
  }
  if(!(facts.keepDetail > 0.0f)) {
    content.note = Text::tr(
        "Keep detail is 0: no pixel settles as sampled, so each needs the cap. Raise Keep detail in the Render "
        "tab to see a map.");
    return;
  }
  if(facts.stillSamples <= uint32_t(least)) {
    content.note = Text::tr(
                       "The still's cap (%1 samples) isn't above the fewest Keep detail trusts (%2): every pixel "
                       "takes the cap. Raise the cap (Samples, in the Render tab) to see a map.")
                       .arg(facts.stillSamples)
                       .arg(least);
    return;
  }
  if(facts.note == DisplayNote::SamplesOff) {
    content.note = Text::tr(
        "The still denoiser isn't running, so there is no map: the picture is shown as it is. It takes DLSS "
        "Ray Reconstruction (an NVIDIA RTX GPU), and the log says if it failed at this size.");
    return;
  }
  if(facts.note == DisplayNote::SamplesStarting) {
    content.note = Text::tr("The still denoiser is starting: the map comes once it has, the picture meanwhile.");
    return;
  }
  // drawn, or the moving view's picture until the still takes over again
  content.ramp = viridisRamp();
  content.rampTip = Text::tr("Samples a pixel of the still needs: violet the fewest Keep detail trusts, yellow the cap");
  content.rampLabels = {QString::number(least), Text::tr("%1 (cap)").arg(facts.stillSamples)};
}
}  // namespace

DisplayLegendContent legendContent(const LegendFacts& facts) {
  DisplayLegendContent content;
  switch(facts.mode) {
    case DisplayMode::Exposure:
      content.bands = exposureBands();
      break;
    case DisplayMode::Density:
      content.ramp    = viridisRamp();
      content.rampTip = Text::tr("Triangle size, violet small to yellow large");
      for(const char* stop : kDensityStops)
        content.rampLabels.push_back(QString::fromUtf8(stop));
      break;
    case DisplayMode::Facing:
      content.noteSwatch = colorOf(io::kFacingAwayColor);
      content.note       = Text::tr("the shading normal turns away from you");
      break;
    case DisplayMode::Time:
      addTime(content, facts);
      break;
    case DisplayMode::Samples:
      addSamples(content, facts);
      break;
    default:
      break;
  }
  return content;
}

QString timeCostTip() {
  return Text::tr("Its pixels' time against the frame's average pixel");
}

QString timeShareTip() {
  return Text::tr("Its share of the frame's time");
}

}  // namespace fv::app
