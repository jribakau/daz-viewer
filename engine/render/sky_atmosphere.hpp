#pragma once

#include "engine/render/shaders/sky/sky_bruneton_io.h.slang"  // ::shaderio::SkyAtmosphereParameters

#include <glm/glm.hpp>

#include <optional>

namespace fv::scene {
struct Ground;
struct Surroundings;
}  // namespace fv::scene

namespace fv::render {

/// The physical sky's atmosphere: Earth's (the old renderer's Earth preset, its aerosol raised from
/// upstream's to a real sky's), its air thinned or thickened to the sky's visibility, over a ground of the
/// floor's grey. What the precomputed tables are built from (SkyAtmosphere), and what every reader of
/// them takes (render/sky.*); pure, so it is tested without a device.
namespace atmosphere {

/// The bake's fixed observer, km above the surface (the old renderer's atmoObserverAltitude, 300 m): the
/// scene's floor stands there, so nothing in it is ever under the ground
inline constexpr float kObserverAltitudeKm = 0.3f;
/// The ground's reflectance the tables' multiple scattering bounces off: average ground, 20% grey, as the
/// floor under a figure is (the old renderer's atmoGroundAlbedo)
inline constexpr float kGroundAlbedo = 0.2f;

/// Earth, with its density profiles (skyBrunetonEarthDefaults): a value-initialised block has none and
/// renders black
::shaderio::SkyAtmosphereParameters earth();
/// The visibility of an air with these at the ground, km (sky_visibility::of): Koschmieder's range,
/// 3.912 over the extinction in the green
float visibilityKm(float rayleighGreen, float aerosolExtinctionGreen);
/// What to multiply the aerosol by for `visibilityKm`; 1 for 0 or less, the atmosphere as it is
/// (sky_visibility::aerosolScale)
float aerosolScale(float visibilityKm, float rayleighGreen, float aerosolExtinctionGreen);
/// The aerosol for a scale: clearer air less of the same aerosol; hazier, the atmosphere's own and the
/// rest water haze, which scatters what it meets and absorbs next to nothing (applyAerosolScale)
void applyAerosolScale(float scale, glm::vec3& scattering, glm::vec3& extinction);
/// How many bounces of light the tables take for an air `depth` deep straight up in the green: four in a
/// clear air, one more for each third of a depth past a quarter, up to twenty (scatteringOrders)
int scatteringOrders(float depth, int clearOrders);

/// What the tables' multiple scattering bounces off for `ground`: the land round the scene where some stands
/// (`land`: a planet's or a meadow's ground seen whole, the old renderer's atmoLandAlbedo), else the floor's
/// grey (kGroundAlbedo), or a body of water over it as it reflects diffuse light (the old renderer's sky_ground)
glm::vec3 groundAlbedo(const scene::Ground& ground, std::optional<glm::vec3> land = std::nullopt);
/// The atmosphere for `surroundings`' physical sky: Earth with its sky's visibility, over its ground (the
/// land's where `land` stands round the scene)
::shaderio::SkyAtmosphereParameters of(const scene::Surroundings& surroundings, std::optional<glm::vec3> land = std::nullopt);

/// How thoroughly the tables are built: the scattering density's zenith samples (azimuth twice that) and
/// the orders of scattering summed, the first included (SkyBruneton::Quality)
struct Quality {
  int  densitySamples                   = 0;
  int  scatteringOrders                 = 0;
  bool operator==(const Quality&) const = default;
  /// Whether tables of this quality are as good as `wanted`'s
  bool atLeast(const Quality& wanted) const {
    return densitySamples >= wanted.densitySamples && scatteringOrders >= wanted.scatteringOrders;
  }
};
/// The reference build, upstream's numbers: ~34 ms on the old renderer's GPU
inline constexpr Quality kFinal{16, 4};
/// What a drag can afford, ~6 ms: a sixteenth of the directions and two bounces, softer in the multiple
/// scattering at twilight, the same by day, and built again final once the edits pause
inline constexpr Quality kPreview{4, 2};
/// The final quality for `parameters`: kFinal's directions, and as many bounces as its air is deep
Quality finalQuality(const ::shaderio::SkyAtmosphereParameters& parameters);

}  // namespace atmosphere

}  // namespace fv::render
