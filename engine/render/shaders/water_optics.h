// The ground's water as a medium (the old renderer's water_optics.h.slang): its index, absorption and
// scattering, and what a body of it reflects as the physical sky's ground. Read by the path tracer
// (ground_water.h) and by C++ (render/sky_atmosphere.cpp gives the sky its ground from it; render/tests).
#ifndef FV_WATER_OPTICS_H
#define FV_WATER_OPTICS_H

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <cmath>
namespace fv::render::shaderio {
using float3 = glm::vec3;
#endif

/// Water's index of refraction
static const float kWaterIor = 1.33F;
/// Pure water's absorption, per metre, over the bands of the sRGB primaries (Pope and Fry 1997: about 630,
/// 550 and 470 nm)
static const float3 kWaterAbsorption = float3(0.29F, 0.055F, 0.011F);
/// Pure seawater's scattering, per metre, over the same bands: Morel's 0.00288 at 500 nm, as the wavelength
/// to the -4.32. Deep water is blue by it, the open sea's colour; its phase function is the molecules'
/// (groundWaterPhase)
static const float3 kWaterScattering = float3(0.00106F, 0.00191F, 0.00376F);
static const float3 kWaterExtinction = kWaterAbsorption + kWaterScattering;
/// What a water surface reflects of diffuse light from above (Lekner and Dorf's re)
static const float kWaterDiffuseReflectance = 0.066F;
/// Gordon's backscatter of deep water over its absorption: 0.33 b_b / a, b_b half the scattering (the
/// molecules' phase function is symmetric)
static const float kWaterBackscatter = 0.33F * 0.5F;
/// Diffuse light crosses the water at a slant: the mean cosine of a sky's light refracted into it
static const float kWaterDiffuseCosine = 0.83F;

/// A diffuse surface under water (Lekner and Dorf 1988): the water's underside sends back r of the light
/// the surface scatters up, most of it by total internal reflection, so what comes out is
/// a / (n^2 (1 - a r)) of what the surface lets in, r = 1 - (1 - re) / n^2. The darker a surface, the more
/// it darkens: 20% grey goes to 12.5%. Never brighter than dry (near white the formula passes 1).
inline float3 groundWetAlbedo(float3 dry) {
  const float  n2       = kWaterIor * kWaterIor;
  const float  internal = 1.0F - (1.0F - kWaterDiffuseReflectance) / n2;
  const float3 wet      = dry / (n2 * (float3(1.0F, 1.0F, 1.0F) - dry * internal));
#ifdef __cplusplus
  return glm::min(dry, wet);
#else
  return min(dry, wet);
#endif
}

/// What a body of water `depth` metres deep over a floor of albedo `floorAlbedo` reflects of diffuse light,
/// as the physical sky's ground (the planet's surface its tables and the clouds' ground bounce take as
/// matte): the surface's own share, and what comes back up through it, out as groundWetAlbedo has it.
/// Below the surface, the floor seen through the water down and up again, and the water's own backscatter
/// over what the floor leaves. The open sea: about 0.066 red and green, 0.096 blue; two metres over white
/// sand, a lagoon's cyan.
inline float3 groundWaterAlbedo(float3 floorAlbedo, float depth) {
  const float  n2       = kWaterIor * kWaterIor;
  const float  re       = kWaterDiffuseReflectance;
  const float  internal = 1.0F - (1.0F - re) / n2;
  const float3 deep     = kWaterBackscatter * kWaterScattering / kWaterAbsorption;
  const float  path     = 2.0F * (depth > 0.0F ? depth : 0.0F) / kWaterDiffuseCosine;
#ifdef __cplusplus
  const float3 through = glm::exp(-kWaterExtinction * path);
#else
  const float3 through = exp(-kWaterExtinction * path);
#endif
  const float3 below = deep + (floorAlbedo - deep) * through;
  return float3(re, re, re) + (1.0F - re) * below / (n2 * (float3(1.0F, 1.0F, 1.0F) - below * internal));
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
