#include "app/readout_text.hpp"

#include "engine/scene/photometry.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>

namespace fv::app {

namespace {
constexpr glm::vec3 kRec709(0.2126f, 0.7152f, 0.0722f);  // luminance's weights
constexpr double    kTwoDecimalsBelowMs = 10.0;          // formatMs: past this, one decimal
constexpr int       kSignificant        = 3;             // figures' significant digits
constexpr int       kMostDecimals       = 6;
constexpr double    kWhole              = 1000.0;  // figures: from here on, a whole number with its thousands apart
constexpr int       kDigitsAGroup       = 3;       // a whole number's digits between its commas: its thousands
constexpr char      kMinus[]            = "−";     // a real minus sign, as the old card had

// A whole number with its thousands apart by commas: 12,300
std::string grouped(long long value) {
  std::string digits = std::to_string(value < 0 ? -value : value);
  for(int at = int(digits.size()) - kDigitsAGroup; at > 0; at -= kDigitsAGroup)
    digits.insert(size_t(at), ",");
  return value < 0 ? "-" + digits : digits;
}
}  // namespace

double graphScale(std::span<const double> frames) {
  double slowest = 0.0;
  for(const double ms : frames)
    slowest = std::max(slowest, ms);
  for(const double scale : kGraphScales)
    if(scale >= slowest)
      return scale;
  return kGraphScales.back();
}

void appendFrames(std::vector<double>& kept, std::span<const double> added, size_t cap) {
  kept.insert(kept.end(), added.begin(), added.end());
  if(kept.size() > cap)
    kept.erase(kept.begin(), kept.begin() + std::ptrdiff_t(kept.size() - cap));
}

std::string formatMs(double ms) {
  return ms >= kTwoDecimalsBelowMs ? std::format("{:.1f}", ms) : std::format("{:.2f}", ms);
}

double luminance(const glm::vec3& rgb) {
  return double(glm::dot(rgb, kRec709));
}

double candelasOf(const glm::vec3& radiance) {
  return luminance(radiance) / scene::kScenePerNit;
}

std::optional<double> stopsFromGrey(double exposed) {
  if(!(exposed > 0.0) || !std::isfinite(exposed))
    return std::nullopt;
  return std::log2(exposed / scene::kMidGrey);
}

std::string figures(double value) {
  if(!std::isfinite(value))
    return "–";
  if(value == 0.0)
    return "0";
  if(std::abs(value) >= kWhole)
    return grouped(std::llround(value));
  const int decimals = std::clamp(kSignificant - 1 - int(std::floor(std::log10(std::abs(value)))), 0, kMostDecimals);
  return std::format("{:.{}f}", value, decimals);
}

Brightness brightness(const glm::vec3& radiance, double exposed, uint32_t samples, bool moving) {
  Brightness out;
  out.candelas = std::format("{} cd/m²", figures(candelasOf(radiance)));
  if(const auto stops = stopsFromGrey(exposed))
    out.stops = std::format("{}{:.1f} stops", *stops >= 0.0 ? "+" : kMinus, std::abs(*stops));
  else
    out.stops = "black";
  out.note = moving ? "moving view: one sample, noisy" : std::format("at {} samples", grouped(samples));
  return out;
}

std::vector<ReadoutRow> materialRows(const render::SurfaceSample& s) {
  std::vector<ReadoutRow> rows;
  const auto triple = [](const glm::vec3& c) { return std::format("{:.3f} {:.3f} {:.3f}", c.x, c.y, c.z); };
  rows.push_back({"Colour", triple(s.baseColor), s.baseColor});
  rows.push_back({"Roughness", figures(s.roughness), std::nullopt});
  rows.push_back({"Metal", figures(s.metallic), std::nullopt});
  if(s.specular > 0.0f)
    rows.push_back({"IOR", std::format("{:.3f}", s.ior), std::nullopt});
  if(s.specular != 1.0f)
    rows.push_back({"Specular", figures(s.specular), std::nullopt});
  if(s.specularColor != glm::vec3(1.0f))
    rows.push_back({"Specular colour", triple(s.specularColor), s.specularColor});
  if(s.specular2 > 0.0f)
    rows.push_back({"Second specular",
                    std::format("{}, roughness {}", figures(s.specular2), figures(s.specular2Roughness)), std::nullopt});
  if(const float most = std::max({s.emission.x, s.emission.y, s.emission.z}); most > 0.0f)
    rows.push_back({"Emission", std::format("{} cd/m²", figures(candelasOf(s.emission))), s.emission / most});
  if(s.opacity < 1.0f)
    rows.push_back({"Opacity", figures(s.opacity), std::nullopt});
  if(!s.front)
    rows.push_back({"Face", "seen from behind", std::nullopt});
  return rows;
}

render::SurfaceSample groundSurface(const glm::vec3& color, float roughness) {
  // as the path tracer's ground hit has it: a dielectric of no metal, glTF's specular
  return {.baseColor = color, .metallic = 0.0f, .roughness = roughness};
}

}  // namespace fv::app
