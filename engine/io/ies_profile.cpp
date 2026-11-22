#include "engine/io/ies_profile.hpp"

#include "engine/core/mapped_file.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <string_view>
#include <vector>

namespace fv::io {

namespace {

constexpr std::string_view kTilt        = "TILT=";
constexpr std::string_view kTiltInclude = "INCLUDE";
constexpr double           kHalfTurnDeg = 180.0;  // the samples' last angle: straight back from the axis

// The rest of an LM-63 file after its TILT line, as numbers: its data is free-form, apart by whitespace
// or commas (some makers' files) across lines, not one value a line
class Numbers {
public:
  Numbers(std::string_view text, size_t from)
      : m_text(text)
      , m_at(from) {}

  template <typename T>
  bool next(T& value) {
    while(m_at < m_text.size() && apart(m_text[m_at]))
      ++m_at;
    if(m_at < m_text.size() && m_text[m_at] == '+')  // which from_chars doesn't take
      ++m_at;
    const size_t start = m_at;
    while(m_at < m_text.size() && !apart(m_text[m_at]))
      ++m_at;
    if(start == m_at)
      return false;
    const auto [end, error] = std::from_chars(m_text.data() + start, m_text.data() + m_at, value);
    return error == std::errc() && end == m_text.data() + m_at;
  }

private:
  static bool apart(char c) { return c == ',' || std::isspace(static_cast<unsigned char>(c)); }

  std::string_view m_text;
  size_t           m_at;
};

// A row's candela at `degrees` from the axis, between the vertical angles given (ascending); none (0)
// outside them
double candelaAt(const std::vector<double>& angles, const double* row, double degrees) {
  if(degrees < angles.front() || degrees > angles.back())
    return 0.0;
  const auto above = std::upper_bound(angles.begin(), angles.end(), degrees);
  if(above == angles.end())
    return row[angles.size() - 1];
  const size_t hi    = size_t(above - angles.begin());
  const size_t lo    = hi == 0 ? 0 : hi - 1;
  const double span  = angles[hi] - angles[lo];
  const double share = span > 0.0 ? (degrees - angles[lo]) / span : 0.0;
  return row[lo] + share * (row[hi] - row[lo]);
}

}  // namespace

std::expected<scene::LightProfile, std::string> parseIesProfile(std::span<const std::byte> bytes, std::string name) {
  const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  const size_t           tilt = text.find(kTilt);
  if(tilt == std::string_view::npos)
    return std::unexpected("it has no TILT line, so it isn't an IES photometric file");
  const size_t lineEnd = text.find_first_of("\r\n", tilt);
  if(lineEnd == std::string_view::npos)
    return std::unexpected("it ends at its TILT line");
  std::string_view tiltValue = text.substr(tilt + kTilt.size(), lineEnd - tilt - kTilt.size());
  while(!tiltValue.empty() && std::isspace(static_cast<unsigned char>(tiltValue.back())))
    tiltValue.remove_suffix(1);

  Numbers numbers(text, lineEnd);
  if(tiltValue == kTiltInclude) {
    // the lamp's tilt table: read past, not applied (a lamp tilted from its rated position is rare)
    int geometry = 0, pairs = 0;
    if(!numbers.next(geometry) || !numbers.next(pairs) || pairs < 0 || pairs > kMaxIesAngles)
      return std::unexpected("its TILT=INCLUDE table is broken");
    double skipped = 0.0;
    for(int i = 0; i < 2 * pairs; ++i)
      if(!numbers.next(skipped))
        return std::unexpected("its TILT=INCLUDE table is cut short");
  }

  int    lamps = 0, verticalCount = 0, horizontalCount = 0, photometricType = 0, units = 0;
  double lumensPerLamp = 0.0, multiplier = 0.0, width = 0.0, length = 0.0, height = 0.0;
  if(!numbers.next(lamps) || !numbers.next(lumensPerLamp) || !numbers.next(multiplier) || !numbers.next(verticalCount)
     || !numbers.next(horizontalCount) || !numbers.next(photometricType) || !numbers.next(units) || !numbers.next(width)
     || !numbers.next(length) || !numbers.next(height))
    return std::unexpected("its photometric header is broken");
  if(verticalCount <= 0 || horizontalCount <= 0 || verticalCount > kMaxIesAngles || horizontalCount > kMaxIesAngles)
    return std::unexpected(std::format("it has {} x {} angles", verticalCount, horizontalCount));
  double ballast = 1.0, futureUse = 0.0, watts = 0.0;
  if(!numbers.next(ballast) || !numbers.next(futureUse) || !numbers.next(watts))
    return std::unexpected("its ballast line is broken");

  std::vector<double> vertical(static_cast<size_t>(verticalCount)), horizontal(static_cast<size_t>(horizontalCount));
  for(double& angle : vertical)
    if(!numbers.next(angle))
      return std::unexpected("its vertical angles are cut short");
  for(double& angle : horizontal)
    if(!numbers.next(angle))
      return std::unexpected("its horizontal angles are cut short");
  std::vector<double> candela(vertical.size() * horizontal.size());
  for(double& value : candela) {
    if(!numbers.next(value))
      return std::unexpected("its candela values are cut short");
    value *= multiplier * ballast;
  }
  // angles out of order (a maker's file listing them from the far end) put in order, their candela with them
  if(!std::ranges::is_sorted(vertical) || !std::ranges::is_sorted(horizontal)) {
    const auto order = [](const std::vector<double>& angles) {
      std::vector<size_t> at(angles.size());
      for(size_t i = 0; i < at.size(); ++i)
        at[i] = i;
      std::ranges::stable_sort(at, [&](size_t a, size_t b) { return angles[a] < angles[b]; });
      return at;
    };
    const std::vector<size_t> byVertical = order(vertical), byHorizontal = order(horizontal);
    std::vector<double> sorted(candela.size()), verticalSorted(vertical.size()), horizontalSorted(horizontal.size());
    for(size_t h = 0; h < horizontal.size(); ++h)
      for(size_t v = 0; v < vertical.size(); ++v)
        sorted[h * vertical.size() + v] = candela[byHorizontal[h] * vertical.size() + byVertical[v]];
    for(size_t v = 0; v < vertical.size(); ++v)
      verticalSorted[v] = vertical[byVertical[v]];
    for(size_t h = 0; h < horizontal.size(); ++h)
      horizontalSorted[h] = horizontal[byHorizontal[h]];
    candela    = std::move(sorted);
    vertical   = std::move(verticalSorted);
    horizontal = std::move(horizontalSorted);
  }

  // each horizontal plane resampled, the planes averaged by the share of the turn each stands for
  // (half the gap to each neighbour: the trapezoid rule over the azimuth); one plane alone is the curve
  std::vector<double> weights(horizontal.size(), 1.0);
  if(horizontal.size() > 1)
    for(size_t h = 0; h < horizontal.size(); ++h)
      weights[h] =
          0.5 * ((h + 1 < horizontal.size() ? horizontal[h + 1] : horizontal[h]) - (h > 0 ? horizontal[h - 1] : horizontal[h]));
  double total = 0.0;
  for(const double w : weights)
    total += w;
  if(!(total > 0.0)) {  // every plane at one angle: each the same share
    std::ranges::fill(weights, 1.0);
    total = double(weights.size());
  }

  scene::LightProfile profile;
  profile.name = std::move(name);
  std::vector<double> curve(scene::LightProfile::kSamples, 0.0);
  for(size_t h = 0; h < horizontal.size(); ++h) {
    const double* row = candela.data() + h * vertical.size();
    for(size_t i = 0; i < curve.size(); ++i)
      curve[i] += weights[h] / total * candelaAt(vertical, row, kHalfTurnDeg * double(i) / double(curve.size() - 1));
  }
  const double peak = *std::ranges::max_element(curve);
  if(!(peak > 0.0))
    return std::unexpected(std::string(kIesGivesNoLight));
  for(size_t i = 0; i < curve.size(); ++i)
    profile.samples[i] = float(std::max(curve[i], 0.0) / peak);
  profile.file.assign(bytes.begin(), bytes.end());
  return profile;
}

std::expected<scene::LightProfile, std::string> readIesProfile(const std::filesystem::path& path) {
  const core::MappedFile file = core::MappedFile::open(path);
  if(!file.ok())
    return std::unexpected(file.error());
  const std::u8string name = path.filename().u8string();
  return parseIesProfile(file.bytes(), std::string(name.begin(), name.end()));
}

}  // namespace fv::io
