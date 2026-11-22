// A planet's part of a frame (render/world_frame.hpp): none without a planet, its sea's sphere by the
// planet's top, its waves going downwind as the old renderer's waterMotion sent them, the water's clock
// only in a wind, the bodies where the figures see them, lit on their dark side by the planet, and the
// lake the eye is in.

#include "engine/render/world_frame.hpp"

#include "engine/scene/color.hpp"

#include <gtest/gtest.h>

#include <cmath>

namespace {

using fv::render::WorldFrame;
using fv::scene::Backdrop;
using fv::scene::BackdropBody;
using fv::scene::WorldDraw;
namespace shaderio = fv::render::shaderio;

WorldDraw planet() {
  WorldDraw w;
  w.radius         = 20000.0;
  w.floor          = 0.5;
  w.centre         = glm::dvec3(0.0, w.floor - w.radius - 3.0, 0.0);  // the figures 3 m over the sea
  w.groundMaterial = 4;
  w.waterMaterial  = 5;
  w.albedo         = glm::vec3(0.2f);
  return w;
}

Backdrop planetBackdrop() {
  Backdrop b;
  b.kind = Backdrop::Kind::Planet;
  return b;
}

}  // namespace

TEST(WorldFrame, NoneWithoutAPlanet) {
  WorldFrame               frame;
  const WorldDraw          w    = planet();
  const shaderio::GpuWorld none = frame.frame(Backdrop{}, &w, fv::scene::Sun{}, glm::vec3(0.0f), true);
  EXPECT_EQ(none.seaTop.w, 0.0f);
  EXPECT_EQ(none.waterMaterial, shaderio::kNoWorldMaterial);
  EXPECT_EQ(none.bodyCount, 0u);
  EXPECT_EQ(frame.frame(planetBackdrop(), nullptr, fv::scene::Sun{}, glm::vec3(0.0f), true).seaTop.w, 0.0f);
}

TEST(WorldFrame, ItsSeaStandsByThePlanetsTopAndItsWavesGoDownwind) {
  WorldFrame      frame;
  const WorldDraw w    = planet();
  Backdrop        b    = planetBackdrop();
  b.waves              = 0.4;
  b.windFrom           = 90.0;  // from +x, the sun's azimuth 90
  shaderio::GpuWorld g = frame.frame(b, &w, fv::scene::Sun{}, glm::vec3(0.0f, 1.7f, 4.0f), true);
  EXPECT_EQ(g.seaTop.w, 20000.0f);
  EXPECT_NEAR(g.seaTop.y, -2.5f, 1e-3f) << "3 m under the floor";
  EXPECT_FLOAT_EQ(g.sea.x, 0.4f);
  EXPECT_FLOAT_EQ(g.sea.y, float(Backdrop::kSeaRipples * 0.4));
  EXPECT_NEAR(g.waterWay.x, -1.0f, 1e-6f) << "toward -x";
  EXPECT_NEAR(std::abs(g.waterWay.z), 3.14159265f, 1e-5f);
  EXPECT_EQ(g.land.z, 1.0f) << "a planet's air counts once, whatever the backdrop's air says (the old app's)";
  EXPECT_EQ(g.land.y, 0.0f) << "and its ground never ends";
  EXPECT_EQ(g.waterMaterial, 5u);
  EXPECT_EQ(g.groundMaterial, 4u);
  // a calm: the water stands, however long it has been
  EXPECT_FALSE(WorldFrame::moves(b, &w));
  frame.advance(3.0);
  EXPECT_EQ(frame.frame(b, &w, fv::scene::Sun{}, glm::vec3(0.0f), true).sea.z, 0.0f);
  // a wind: its clock runs, wrapped
  b.wind = 20.0;
  EXPECT_TRUE(WorldFrame::moves(b, &w));
  EXPECT_FLOAT_EQ(frame.frame(b, &w, fv::scene::Sun{}, glm::vec3(0.0f), true).sea.z, 3.0f);
  frame.advance(WorldFrame::kClockWrap);
  EXPECT_NEAR(frame.frame(b, &w, fv::scene::Sun{}, glm::vec3(0.0f), true).sea.z, 3.0f, 1e-6f);
}

TEST(WorldFrame, TheBodiesStandWhereTheFiguresSeeThemLitByThePlanet) {
  WorldFrame      frame;
  const WorldDraw w = planet();
  Backdrop        b = planetBackdrop();
  b.bodies = {BackdropBody{.radiusKm = 10.0, .distanceKm = 200.0, .azimuthDeg = 0.0, .elevationDeg = 0.0, .color = 0x808080},
              BackdropBody{.azimuthDeg = 90.0, .kind = BackdropBody::Kind::Gas}};
  fv::scene::Sun sun;
  sun.azimuthDeg             = 0.0f;  // behind the first, so it sees the planet's sunlit face
  sun.elevationDeg           = 10.0f;
  const shaderio::GpuWorld g = frame.frame(b, &w, sun, glm::vec3(0.0f), true);
  ASSERT_EQ(g.bodyCount, 2u);
  // the first straight ahead (+z) on the figures' horizon, 200 km off
  EXPECT_NEAR(g.bodyPlace[0].z, 200000.0f, 1.0f);
  EXPECT_NEAR(g.bodyPlace[0].y, 0.5f, 1e-3f);
  EXPECT_EQ(g.bodyPlace[0].w, 10000.0f);
  EXPECT_NEAR(g.bodyLook[0].x, fv::scene::linearFromSrgb(0x808080).x, 1e-6f);
  EXPECT_EQ(g.bodyLook[1].w, 1.0f) << "gas";
  // the planet lights the first's dark side (its own slot), the second the first a little
  EXPECT_GT(g.bodyFill[0].x, 0.0f);
  EXPECT_GE(g.bodyFill[1].x, 0.0f);
  // summed once: the same frame again gives the same light
  EXPECT_EQ(frame.frame(b, &w, sun, glm::vec3(0.0f), true).bodyFill[0].x, g.bodyFill[0].x);
}

// The bodies are the physical sky's (the old renderer's skyHasWorld): under a studio, a photograph or a
// colour none is drawn, nor dims the sun
TEST(WorldFrame, TheBodiesAreSeenUnderThePhysicalSkyAlone) {
  WorldFrame      frame;
  const WorldDraw w = planet();
  Backdrop        b = planetBackdrop();
  b.bodies          = {BackdropBody{}};
  EXPECT_EQ(frame.frame(b, &w, fv::scene::Sun{}, glm::vec3(0.0f), false).bodyCount, 0u);
  EXPECT_EQ(frame.frame(b, &w, fv::scene::Sun{}, glm::vec3(0.0f), true).bodyCount, 1u);
  for(const auto source : {fv::scene::Environment::Source::Studio, fv::scene::Environment::Source::Image,
                           fv::scene::Environment::Source::Plain, fv::scene::Environment::Source::None}) {
    fv::scene::Environment environment;
    environment.source = source;
    EXPECT_FALSE(WorldFrame::skyHasWorld(environment));
  }
  // an environment that has a physical sky, as the sky's lane gives it
  struct Skied {
    enum class Source { Studio, Sky };
    Source source = Source::Studio;
  };
  EXPECT_FALSE(WorldFrame::skyHasWorld(Skied{}));
  EXPECT_TRUE(WorldFrame::skyHasWorld(Skied{.source = Skied::Source::Sky}));
}

TEST(WorldFrame, ThePathsStartInTheLakeTheEyeIsIn) {
  WorldFrame frame;
  WorldDraw  w = planet();
  w.waterAt    = [](const glm::dvec3& p) { return p.y < 0.0 ? 12.0 : WorldDraw::kNoWater; };
  EXPECT_EQ(frame.frame(planetBackdrop(), &w, fv::scene::Sun{}, glm::vec3(0.0f, 1.0f, 0.0f), true).sea.w, shaderio::kNoWorldWater);
  EXPECT_EQ(frame.frame(planetBackdrop(), &w, fv::scene::Sun{}, glm::vec3(0.0f, -1.0f, 0.0f), true).sea.w, 12.0f);
  // a step under a hand's breadth isn't looked at again
  EXPECT_EQ(frame.frame(planetBackdrop(), &w, fv::scene::Sun{}, glm::vec3(0.0f, -1.0f, 0.05f), true).sea.w, 12.0f);
}

TEST(WorldFrame, AShadowRayMeetsTheGrassOnlyWhenItsShadowsAreAskedFor) {
  WorldFrame               frame;
  const shaderio::GpuWorld none = frame.frame(Backdrop{}, nullptr, fv::scene::Sun{}, glm::vec3(0.0f), true);
  EXPECT_EQ(none.shadowMask, shaderio::kWorldAllInstances) << "every instance, without a planet too";
  const WorldDraw          w     = planet();
  const shaderio::GpuWorld drawn = frame.frame(planetBackdrop(), &w, fv::scene::Sun{}, glm::vec3(0.0f), true);
  EXPECT_EQ(WorldFrame::withShadows(drawn, true).shadowMask, shaderio::kWorldAllInstances);
  const uint32_t off = WorldFrame::withShadows(drawn, false).shadowMask;
  EXPECT_EQ(off & shaderio::kWorldShadowlessMask, 0u);
  EXPECT_NE(off & 0x01u, 0u) << "the rest still shadows";
}

TEST(WorldFrame, LandRoundTheSceneGivesWayToTheSkyAndCountsItsAirAsTheBackdropSays) {
  // the old app's rule: the backdrop's air counts over land, once over a planet's ground and the scene's own;
  // and the land fades into the physical sky's ground from 0.6 of its reach to 0.96 (kLandFadeFrom, To)
  WorldFrame frame;
  WorldDraw  land;
  land.land  = true;
  land.reach = 8000.0;
  Backdrop meadow;
  meadow.kind                = Backdrop::Kind::Meadow;
  meadow.air                 = 6.0;
  const shaderio::GpuWorld g = frame.frame(meadow, &land, fv::scene::Sun{}, glm::vec3(0.0f), true);
  EXPECT_EQ(g.seaTop.w, 0.0f) << "no sea";
  EXPECT_EQ(g.bodyCount, 0u);
  EXPECT_FLOAT_EQ(g.land.x, 4800.0f);
  EXPECT_FLOAT_EQ(g.land.y, 7680.0f);
  EXPECT_EQ(g.land.z, 6.0f);
  const shaderio::GpuWorld none = frame.frame(Backdrop{}, nullptr, fv::scene::Sun{}, glm::vec3(0.0f), true);
  EXPECT_EQ(none.land, glm::vec4(0.0f, 0.0f, 1.0f, 0.0f));
  // the bodies are lit from the sun's way, whatever lights the scene
  fv::scene::Sun sun;
  sun.azimuthDeg    = 90.0f;
  sun.elevationDeg  = 10.0f;
  const WorldDraw w = planet();
  EXPECT_EQ(glm::vec3(frame.frame(planetBackdrop(), &w, sun, glm::vec3(0.0f), true).bodySun), sun.direction());
}
