#include "engine/render/night_stars.hpp"

#include <algorithm>
#include <cmath>

namespace shaderio {
// the night sky's arithmetic, as the shaders have it (it includes nothing and declares no namespace)
#include "engine/render/shaders/sky/night_sky.h.slang"
}  // namespace shaderio

namespace fv::render::night {

namespace {
const CatalogStar kCatalog[] = {
#include "engine/render/star_catalog.inc"
};

// the colour matching's span and step, nm
constexpr double kFirstNm = 380.0, kLastNm = 780.0, kStepNm = 5.0;
// Planck's second radiation constant, m K
constexpr double kSecondRadiation = 1.4388e-2;
constexpr double kNanometre       = 1e-9;
// the sun's temperature, K, whose light is white to the eye under it; and its B-V
constexpr double kSunKelvin = 5778.0;
// B-V's range Ballesteros' formula is read over, and its constants
constexpr double kBluest = -0.4, kReddest = 2.0;
constexpr double kBallesteros = 4600.0, kBallesterosA = 0.92, kBallesterosB = 1.7, kBallesterosC = 0.62;
constexpr float  kLeastLuminance = 1e-6f;

// The Planck spectrum at `kelvin` through the CIE 1931 colour matching functions (Wyman, Sloan and
// Shirley's fits, 2013), to linear Rec. 709, at Y 1
glm::vec3 blackBody(double kelvin) {
  const auto g = [](double x, double mu, double s1, double s2) {
    const double t = (x - mu) / (x < mu ? s1 : s2);
    return std::exp(-0.5 * t * t);
  };
  double X = 0, Y = 0, Z = 0;
  for(double nm = kFirstNm; nm <= kLastNm; nm += kStepNm) {
    const double l     = nm * kNanometre;
    const double power = 1.0 / (l * l * l * l * l * (std::exp(kSecondRadiation / (l * kelvin)) - 1.0));
    X += power * (1.056 * g(nm, 599.8, 37.9, 31.0) + 0.362 * g(nm, 442.0, 16.0, 26.7) - 0.065 * g(nm, 501.1, 20.4, 26.2));
    Y += power * (0.821 * g(nm, 568.8, 46.9, 40.5) + 0.286 * g(nm, 530.9, 16.3, 31.1));
    Z += power * (1.217 * g(nm, 437.0, 11.8, 36.0) + 0.681 * g(nm, 459.0, 26.0, 13.8));
  }
  const glm::dvec3 rgb(3.2406 * X - 1.5372 * Y - 0.4986 * Z, -0.9689 * X + 1.8758 * Y + 0.0415 * Z,
                       0.0557 * X - 0.2040 * Y + 1.0570 * Z);
  return glm::vec3(glm::max(rgb, glm::dvec3(0.0)) / Y);
}
}  // namespace

std::span<const CatalogStar> catalog() {
  return kCatalog;
}

glm::vec3 starColor(float bv) {
  const double b = std::clamp(double(bv), kBluest, kReddest);
  const double t = kBallesteros * (1.0 / (kBallesterosA * b + kBallesterosB) + 1.0 / (kBallesterosA * b + kBallesterosC));
  const glm::vec3 c = blackBody(t) / blackBody(kSunKelvin);
  return c / std::max(0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z, kLeastLuminance);
}

StarTables buildStarTables(std::span<const CatalogStar> stars) {
  StarTables out;
  out.cells.resize(size_t(NIGHT_STAR_CELLS_RA) * NIGHT_STAR_CELLS_DEC);
  std::vector<std::pair<uint32_t, ::shaderio::NightStar>> binned;
  binned.reserve(stars.size());
  for(const CatalogStar& s : stars) {
    ::shaderio::NightStar n{};
    n.direction = ::shaderio::celestialUnit(s.ra, s.dec);
    n.light     = starColor(s.bv) * ::shaderio::starLightShare(s.v);
    const uint32_t cell =
        uint32_t(::shaderio::nightStarRow(n.direction) * NIGHT_STAR_CELLS_RA + ::shaderio::nightStarColumn(n.direction));
    binned.push_back({cell, n});
  }
  std::ranges::stable_sort(binned, {}, [](const auto& b) { return b.first; });
  out.stars.reserve(binned.size());
  for(const auto& [cell, star] : binned) {
    ::shaderio::NightStarCell& c = out.cells[cell];
    if(c.count == 0)
      c.first = uint32_t(out.stars.size());
    c.count++;
    out.stars.push_back(star);
  }
  return out;
}

}  // namespace fv::render::night
