// The physical sky's pure parts: its atmosphere (the old renderer's Earth, its air to a visibility, the
// bounces its tables take), the stars' tables, and the clouds' parameter block
#include "engine/render/night_stars.hpp"
#include "engine/render/sky_atmosphere.hpp"
#include "engine/render/sky.hpp"
#include "engine/render/sky_clouds.hpp"
#include "engine/scene/sky_light.hpp"
#include "engine/scene/surroundings.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <numeric>

using namespace fv::render;

namespace {
// A profile's density at `altitude` km as upstream's GetProfileDensity has it: the first layer below its
// width, the second above, each exp, linear and constant terms, clamped to 0..1
float densityAt(const ::shaderio::DensityProfile& profile, float altitude) {
  const ::shaderio::DensityProfileLayer& layer = altitude < profile.layers[0].width ? profile.layers[0] : profile.layers[1];
  const float d = layer.expTerm * std::exp(layer.expScale * altitude) + layer.linearTerm * altitude + layer.constantTerm;
  return std::clamp(d, 0.0f, 1.0f);
}

// The optical depth straight up through the atmosphere in the green, by the midpoint rule
double zenithDepth(const ::shaderio::SkyAtmosphereParameters& p) {
  constexpr int steps = 20000;
  const double  top   = p.topRadius - p.bottomRadius;
  double        depth = 0.0;
  for(int i = 0; i < steps; ++i) {
    const float h = float((i + 0.5) * top / steps);
    depth += (p.rayleighScattering.y * densityAt(p.rayleighDensity, h) + p.mieExtinction.y * densityAt(p.mieDensity, h)
              + p.absorptionExtinction.y * densityAt(p.absorptionDensity, h))
             * top / steps;
  }
  return depth;
}

fv::scene::Surroundings skyOf(float visibilityKm) {
  fv::scene::Surroundings s;
  s.environment.source = fv::scene::Environment::Source::Sky;
  s.sky.visibilityKm   = visibilityKm;
  return s;
}
}  // namespace

TEST(SkyAtmosphere, EarthsOwnAirIsAClearDaysAndTheVisibilityMakesItHazier) {
  const ::shaderio::SkyAtmosphereParameters own = atmosphere::of(skyOf(0.0f));
  // the old renderer's: about 49 km, a clear day
  EXPECT_NEAR(atmosphere::visibilityKm(own.rayleighScattering.y, own.mieExtinction.y), 48.76, 0.01);
  for(float wanted : {1.0f, 5.0f, 15.0f, 120.0f}) {
    const ::shaderio::SkyAtmosphereParameters p = atmosphere::of(skyOf(wanted));
    EXPECT_NEAR(atmosphere::visibilityKm(p.rayleighScattering.y, p.mieExtinction.y), wanted, wanted * 1e-4) << wanted;
  }
  // a mist is water: what is added scatters nearly all it takes, where the clearer air is less of the same dust
  const ::shaderio::SkyAtmosphereParameters mist = atmosphere::of(skyOf(2.0f));
  EXPECT_GT(mist.mieScattering.y / mist.mieExtinction.y, own.mieScattering.y / own.mieExtinction.y);
  const ::shaderio::SkyAtmosphereParameters clear = atmosphere::of(skyOf(150.0f));
  EXPECT_NEAR(clear.mieScattering.y / clear.mieExtinction.y, own.mieScattering.y / own.mieExtinction.y, 1e-6);
  // the bounces the tables take: Earth's four, a 2 km mist's eleven (the old renderer's sky_visibility)
  EXPECT_EQ(atmosphere::finalQuality(own), atmosphere::kFinal);
  EXPECT_EQ(atmosphere::finalQuality(mist).scatteringOrders, 11);
  EXPECT_EQ(atmosphere::finalQuality(atmosphere::of(skyOf(15.0f))).scatteringOrders, 5);
}

TEST(SkyAtmosphere, ItsProfilesGiveEarthsTransmittanceStraightUp) {
  const ::shaderio::SkyAtmosphereParameters p = atmosphere::of(skyOf(0.0f));
  // Rayleigh's 8 km and the aerosol's 1.2 km scale heights, and the ozone's tent from 10 to 40 km, a peak of 1 at 25
  EXPECT_NEAR(densityAt(p.rayleighDensity, 8.0f), std::exp(-1.0f), 1e-6f);
  EXPECT_NEAR(densityAt(p.mieDensity, 1.2f), std::exp(-1.0f), 1e-6f);
  EXPECT_NEAR(densityAt(p.absorptionDensity, 25.0f), 1.0f, 1e-5f);
  EXPECT_NEAR(densityAt(p.absorptionDensity, 10.0f), 0.0f, 1e-5f);
  EXPECT_NEAR(densityAt(p.absorptionDensity, 40.0f), 0.0f, 1e-5f);
  // the optical depth through the whole of it: each gas its coefficient times its height, the ozone its
  // peak times half the tent's width
  const double expected = p.rayleighScattering.y * 8.0 * (1.0 - std::exp(-60.0 / 8.0)) + p.mieExtinction.y * 1.2
                          + p.absorptionExtinction.y * 15.0;
  EXPECT_NEAR(zenithDepth(p), expected, 1e-4);
  EXPECT_NEAR(std::exp(-zenithDepth(p)), 0.805, 0.002);  // the green's transmittance at the zenith from sea level
  // and nothing in it unset: a value-initialised block would have no air
  EXPECT_GT(p.rayleighDensity.layers[1].expTerm, 0.0f);
  EXPECT_EQ(p.bottomRadius, 6360.0f);
  EXPECT_EQ(p.topRadius, 6420.0f);
}

TEST(NightStars, TheCatalogueIsBinnedByTheSkysGrid) {
  const auto catalog = night::catalog();
  ASSERT_EQ(catalog.size(), 8404u);          // the Yale Bright Star Catalogue to V 6.5
  EXPECT_NEAR(catalog[0].v, -1.46f, 1e-6f);  // Sirius
  const night::StarTables tables = night::buildStarTables(catalog);
  EXPECT_EQ(tables.stars.size(), catalog.size());
  EXPECT_EQ(tables.cells.size(), 180u * 90u);  // two degrees a cell of right ascension and declination
  EXPECT_EQ(std::accumulate(tables.cells.begin(), tables.cells.end(), 0u,
                            [](uint32_t n, const auto& c) { return n + c.count; }),
            uint32_t(catalog.size()));
  // a sunlike star is white, a cool one red, a hot one blue, each of luminance 1
  const glm::vec3 sun = night::starColor(0.65f), red = night::starColor(1.85f), blue = night::starColor(-0.2f);
  EXPECT_NEAR(sun.x / sun.z, 1.0f, 0.05f);
  EXPECT_GT(red.x, red.z);
  EXPECT_GT(blue.z, blue.x);
  EXPECT_NEAR(0.2126f * red.x + 0.7152f * red.y + 0.0722f * red.z, 1.0f, 1e-4f);
  // Sirius's light against the sun's: 10^(-0.4 (-1.46 + 26.74))
  const auto brightest = std::ranges::max_element(tables.stars, {}, [](const auto& s) { return s.light.y; });
  EXPECT_NEAR(std::log10(brightest->light.y), -0.4 * (-1.46 + 26.74), 0.1);
}

TEST(SkyClouds, TheTiersAreTheOldRenderersAndEachSeedAnotherArrangement) {
  fv::scene::Clouds none;
  EXPECT_EQ(cloudTopKm(none), 0.0f);
  EXPECT_EQ(cloudSunlitGround(none), 1.0f);
  fv::scene::Clouds                     cumulus{.coverage = 0.5f};
  const ::shaderio::SkyCloudsParameters p = cloudBakeParameters(cumulus, false);
  EXPECT_GT(p.maxHeight, p.minHeight);
  EXPECT_GT(p.densityScales.x, 0.0f);
  EXPECT_EQ(cloudTopKm(cumulus), p.maxHeight);
  EXPECT_LT(cloudSunlitGround(cumulus), 1.0f);
  // a preview is lighter: fewer marches
  EXPECT_LE(cloudBakeParameters(cumulus, true).maxIterations, p.maxIterations);
  // cirrus stands higher than the low tier
  fv::scene::Clouds cirrus{.high = 0.5f};
  EXPECT_GT(cloudBakeParameters(cirrus, false).minHeight, p.minHeight);
  EXPECT_NE(cloudSeedOffsetKm(0), cloudSeedOffsetKm(1));
  EXPECT_EQ(cloudType(fv::scene::Clouds::Kind::Stratus), 2);
}

TEST(Sky, TheFieldIsBakedAgainOnlyForWhatItsBakeReads) {
  // the Sun Intensity slider, the Sunlight switch, the moon's face: the frame's SkyFrame alone, not a bake
  fv::scene::Surroundings s        = skyOf(0.0f);
  s.sun.elevationDeg               = 30.0f;
  const Sky::BakedLight   was      = Sky::bakedOf(fv::scene::skyLightOf(s));
  fv::scene::Surroundings brighter = s;
  brighter.sun.intensity *= 2.0f;
  EXPECT_NE(fv::scene::skyLightOf(brighter), fv::scene::skyLightOf(s));
  EXPECT_EQ(Sky::bakedOf(fv::scene::skyLightOf(brighter)), was);
  fv::scene::Surroundings off = s;
  off.sun.on                  = false;
  EXPECT_EQ(Sky::bakedOf(fv::scene::skyLightOf(off)), was);
  // the sun moved: the sky's light is elsewhere
  fv::scene::Surroundings turned = s;
  turned.sun.azimuthDeg += 40.0f;
  EXPECT_NE(Sky::bakedOf(fv::scene::skyLightOf(turned)), was);
  // the night sky on after dusk: its glow is in the field
  fv::scene::Surroundings night = s;
  night.sun.elevationDeg        = -15.0f;
  night.sky.night               = false;
  const Sky::BakedLight dark    = Sky::bakedOf(fv::scene::skyLightOf(night));
  night.sky.night               = true;
  EXPECT_NE(Sky::bakedOf(fv::scene::skyLightOf(night)), dark);
}

TEST(Sky, AGroundOfWaterEditedIsAnEditOfTheSkyItsAirBouncesOff) {
  // the floor's grey wherever there is no water; a body of water's own, by its colour and depth
  fv::scene::Surroundings s = skyOf(0.0f);
  EXPECT_EQ(fv::render::atmosphere::groundAlbedo(s.ground), glm::vec3(fv::render::atmosphere::kGroundAlbedo));
  fv::scene::Surroundings water = s;
  water.ground.mode             = fv::scene::Ground::Mode::Water;
  water.ground.depthM           = 0.5f;
  EXPECT_EQ(fv::render::atmosphere::of(water).groundAlbedo, fv::render::atmosphere::groundAlbedo(water.ground));
  EXPECT_NE(fv::render::atmosphere::groundAlbedo(water.ground), fv::render::atmosphere::groundAlbedo(s.ground));
  EXPECT_TRUE(Sky::sameSky(s, s));
  EXPECT_FALSE(Sky::sameSky(s, water));
  // a drag of its depth or its colour is a drag of the sky: its quick tables until the edits pause
  fv::scene::Surroundings deeper = water;
  deeper.ground.depthM           = 1.5f;
  EXPECT_FALSE(Sky::sameSky(water, deeper));
  fv::scene::Surroundings tinted = water;
  tinted.ground.color            = glm::vec3(0.1f, 0.3f, 0.2f);
  EXPECT_FALSE(Sky::sameSky(water, tinted));
  // a floor's colour the air doesn't bounce off: the same sky
  fv::scene::Surroundings floor = s;
  floor.ground.color            = glm::vec3(0.6f, 0.1f, 0.1f);
  EXPECT_TRUE(Sky::sameSky(s, floor));
}

TEST(SkyAtmosphere, LandRoundTheSceneIsTheGroundItsAirBouncesOff) {
  // the old renderer's atmoLandAlbedo: a planet's or a meadow's ground seen whole, in place of the floor's
  fv::scene::Surroundings s;
  s.ground.mode       = fv::scene::Ground::Mode::Water;
  s.ground.depthM     = 2.0f;
  const glm::vec3 own = atmosphere::groundAlbedo(s.ground);
  const glm::vec3 land(0.08f, 0.12f, 0.05f);
  EXPECT_NE(own, land);
  EXPECT_EQ(atmosphere::groundAlbedo(s.ground, land), land);
  EXPECT_EQ(atmosphere::of(s, land).groundAlbedo, land);
  EXPECT_EQ(atmosphere::of(s).groundAlbedo, own);
}
