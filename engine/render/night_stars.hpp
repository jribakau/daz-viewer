#pragma once

#include "engine/render/shaders/sky/sky_io.h.slang"  // ::shaderio::NightStar, NightStarCell

#include <glm/glm.hpp>

#include <span>
#include <vector>

namespace fv::render::night {

/// A star as the catalogue gives it (star_catalog.inc, the Yale Bright Star Catalogue to the eye's limit):
/// J2000 right ascension and declination, degrees; its V magnitude; its B-V
struct CatalogStar {
  float ra;
  float dec;
  float v;
  float bv;
};

/// The catalogue, brightest first (the old renderer's night_stars)
std::span<const CatalogStar> catalog();

/// A star's colour by its B-V, linear Rec. 709 at luminance 1: the black body at the temperature
/// Ballesteros' formula gives it (2012), against the sun's own, so a B-V of 0.65 is white
glm::vec3 starColor(float bv);

/// The stars as the path tracer reads them (shaders/sky/night_sky.h.slang): each a direction and its light
/// against the sun's above the air in its colour, grouped by the cell of the grid of right ascension and
/// declination it is in, and each cell's first star and count
struct StarTables {
  std::vector<::shaderio::NightStar> stars;
  std::vector<::shaderio::NightStarCell> cells;  ///< NIGHT_STAR_CELLS_RA x NIGHT_STAR_CELLS_DEC, rows of right ascension
};
StarTables buildStarTables(std::span<const CatalogStar> stars);

}  // namespace fv::render::night
