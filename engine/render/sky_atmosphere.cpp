#include "engine/render/sky_atmosphere.hpp"

#include "engine/render/shaders/water_optics.h"
#include "engine/scene/surroundings.hpp"

#include <algorithm>
#include <cmath>

namespace fv::render::atmosphere {

namespace {
// Koschmieder's: -ln(0.02), the contrast a dark object keeps at the visibility
constexpr float kKoschmieder = 3.912f;
// the aerosol is never scaled past these: below, Rayleigh alone already limits the range; above, the
// tables' march is no longer of a thin medium
constexpr float kLeastAerosol = 0.05f;
constexpr float kMostAerosol  = 200.0f;
// a mist's droplets are water: the share of the haze added past the atmosphere's own that is scattered
constexpr float kAddedHazeAlbedo = 0.99f;
// the bounces: a clear air's depth, one more order a third of a depth past it, at most this many
constexpr float kClearDepth     = 0.25f;
constexpr float kOrdersPerDepth = 3.0f;
constexpr int   kMostOrders     = 20;
// the least a scale height or a share is taken as, so a division by it stays finite
constexpr float kLeast = 1e-3f;
constexpr float kNoAir = 1e-6f;

// Earth's (the old renderer's Earth preset and its settings' defaults): its aerosol upstream's raised to a
// real sky's, 0.06/km at the ground, which a scene of daylight HDRs matched
constexpr glm::vec3 kRayleighScattering{0.00580234f, 0.0135578f, 0.0331f};     // 1/km at the surface
constexpr glm::vec3 kMieScattering{0.06f, 0.06f, 0.06f};                       // 1/km at the surface
constexpr float     kMieAlbedo           = 0.9f;                               // scattering over extinction
constexpr float     kMieAnisotropy       = 0.8f;                               // Cornette-Shanks g
constexpr float     kRayleighScaleHeight = 8.0f;                               // km
constexpr float     kMieScaleHeight      = 1.2f;                               // km
constexpr glm::vec3 kOzoneExtinction{0.000649717f, 0.0018809f, 8.50167e-05f};  // 1/km at the tent's peak
constexpr float     kOzoneCenter  = 25.0f;                                     // km
constexpr float     kOzoneWidth   = 30.0f;                                     // km, zero to zero
constexpr float     kBottomRadius = 6360.0f;                                   // km
constexpr float     kThickness    = 60.0f;                                     // km
}  // namespace

::shaderio::SkyAtmosphereParameters earth() {
  ::shaderio::SkyAtmosphereParameters p{};  // the scalars carry Earth's; the profiles don't
  // Rayleigh and Mie fall off exponentially; layer 0 is the zero padding upstream inserts, so the real
  // profile is layer 1
  p.rayleighDensity.layers[1].expTerm  = 1.0f;
  p.rayleighDensity.layers[1].expScale = -1.0f / kRayleighScaleHeight;
  p.mieDensity.layers[1].expTerm       = 1.0f;
  p.mieDensity.layers[1].expScale      = -1.0f / kMieScaleHeight;
  // ozone, a tent: zero at centre - width/2, one at the centre, zero at centre + width/2; layer 0 the
  // rise, layer 1 the fall
  const float slope                          = 2.0f / kOzoneWidth;
  p.absorptionDensity.layers[0].width        = kOzoneCenter;
  p.absorptionDensity.layers[0].linearTerm   = slope;
  p.absorptionDensity.layers[0].constantTerm = 1.0f - kOzoneCenter * slope;
  p.absorptionDensity.layers[1].linearTerm   = -slope;
  p.absorptionDensity.layers[1].constantTerm = 1.0f + kOzoneCenter * slope;
  return p;
}

float visibilityKm(float rayleighGreen, float aerosolExtinctionGreen) {
  return kKoschmieder / std::max(rayleighGreen + aerosolExtinctionGreen, kNoAir);
}

float aerosolScale(float visibility, float rayleighGreen, float aerosolExtinctionGreen) {
  if(!(visibility > 0.0f) || !(aerosolExtinctionGreen > 0.0f))
    return 1.0f;
  const float wanted = kKoschmieder / visibility - rayleighGreen;
  return std::clamp(wanted / aerosolExtinctionGreen, kLeastAerosol, kMostAerosol);
}

void applyAerosolScale(float scale, glm::vec3& scattering, glm::vec3& extinction) {
  if(scale <= 1.0f) {
    scattering *= scale;
    extinction *= scale;
    return;
  }
  const glm::vec3 added = extinction * (scale - 1.0f);
  scattering += added * kAddedHazeAlbedo;
  extinction += added;
}

int scatteringOrders(float depth, int clearOrders) {
  const float past = std::max(depth - kClearDepth, 0.0f) * kOrdersPerDepth;
  return std::min(clearOrders + int(std::ceil(std::min(past, float(kMostOrders)))), std::max(clearOrders, kMostOrders));
}

::shaderio::SkyAtmosphereParameters of(const scene::Surroundings& surroundings) {
  ::shaderio::SkyAtmosphereParameters p = earth();
  p.rayleighScattering                  = kRayleighScattering;
  p.mieScattering                       = kMieScattering;
  p.miePhaseFunctionG                   = kMieAnisotropy;
  // what the aerosol removes; it gives back the scattering, its albedo the ratio
  p.mieExtinction = kMieScattering / std::max(kMieAlbedo, kLeast);
  // a visibility asked for is the aerosol scaled to it: more or less of the same haze
  const float haze = aerosolScale(surroundings.sky.visibilityKm, kRayleighScattering.y, p.mieExtinction.y);
  applyAerosolScale(haze, p.mieScattering, p.mieExtinction);
  p.absorptionExtinction = kOzoneExtinction;
  // the ground the multiple scattering bounces off: the floor's grey, or a body of water over it as it reflects
  // diffuse light (the old renderer's sky_ground)
  const scene::Ground& ground = surroundings.ground;
  p.groundAlbedo              = ground.mode == scene::Ground::Mode::Water && ground.depthM > 0.0f ?
                                    shaderio::groundWaterAlbedo(ground.color, ground.depthM) :
                                    glm::vec3(kGroundAlbedo);
  p.bottomRadius              = kBottomRadius;
  p.topRadius                 = kBottomRadius + kThickness;
  return p;
}

Quality finalQuality(const ::shaderio::SkyAtmosphereParameters& p) {
  // a profile's scale height from its exponential layer (layer 0 is upstream's padding)
  const auto height = [](const ::shaderio::DensityProfile& d) {
    const float s = d.layers[1].expScale;
    return s < 0.0f ? -1.0f / s : 0.0f;
  };
  const float depth = p.rayleighScattering.y * height(p.rayleighDensity) + p.mieExtinction.y * height(p.mieDensity);
  return {kFinal.densitySamples, scatteringOrders(depth, kFinal.scatteringOrders)};
}

}  // namespace fv::render::atmosphere
