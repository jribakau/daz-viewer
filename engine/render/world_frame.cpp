#include "engine/render/world_frame.hpp"

#include "engine/scene/color.hpp"
#include "engine/scene/math.hpp"
#include "engine/world/body_light.hpp"

#include <algorithm>
#include <cmath>

namespace fv::render {

namespace {
constexpr double kMetresAKm = 1000.0;
/// A body's face summed this finely for what it gives the others' dark sides (the old renderer's sumLights)
constexpr int kFillSteps = 16;
}  // namespace

bool WorldFrame::moves(const scene::Backdrop& backdrop, const scene::WorldDraw* world) {
  return world && !world->land && backdrop.isPlanet() && backdrop.wind > 0.0;
}

glm::vec4 WorldFrame::landOf(const scene::Backdrop& backdrop, const scene::WorldDraw* world) {
  if(!world || !world->land || backdrop.isPlanet() || !(world->reach > 0.0))
    return glm::vec4(0.0f, 0.0f, 1.0f, 0.0f);
  const auto reach = float(world->reach);
  return glm::vec4(kLandFadeFrom * reach, kLandFadeTo * reach, float(std::max(backdrop.air, 0.0)), 0.0f);
}

shaderio::GpuWorld WorldFrame::withShadows(shaderio::GpuWorld frame, bool grassShadows) {
  frame.shadowMask = grassShadows ? shaderio::kWorldAllInstances : shaderio::kWorldAllInstances & ~shaderio::kWorldShadowlessMask;
  return frame;
}

void WorldFrame::advance(double seconds) {
  if(seconds > 0.0 && std::isfinite(seconds))
    m_seconds = std::fmod(m_seconds + seconds, kClockWrap);
}

shaderio::GpuWorld WorldFrame::frame(const scene::Backdrop&  backdrop,
                                     const scene::WorldDraw* world,
                                     const scene::Sun&       sun,
                                     const glm::vec3&        eye,
                                     bool                    bodiesSeen) {
  shaderio::GpuWorld g{};
  g.shadowMask     = shaderio::kWorldAllInstances;
  g.sea            = glm::vec4(0.0f, 0.0f, 0.0f, shaderio::kNoWorldWater);
  g.waterMaterial  = shaderio::kNoWorldMaterial;
  g.groundMaterial = shaderio::kNoWorldMaterial;
  g.bodySun        = glm::vec4(sun.direction(), 0.0f);
  g.land           = landOf(backdrop, world);
  if(!world || world->land || !backdrop.isPlanet() || !(world->radius > 0.0))
    return g;
  const glm::dvec3 top = world->centre + glm::dvec3(0.0, world->radius, 0.0);
  g.seaTop             = glm::vec4(glm::vec3(top), float(world->radius));
  // the lake or the river the eye is in, looked up again once it has gone a hand's breadth
  if(world != m_eyeWorld || glm::distance(eye, m_eyeFor) > kEyeStep) {
    m_eyeWorld         = world;
    m_eyeFor           = eye;
    const double level = world->waterAt ? world->waterAt(glm::dvec3(eye)) : scene::WorldDraw::kNoWater;
    m_eyeWater         = level > 0.0 ? float(level) : shaderio::kNoWorldWater;
  }
  // its swell and the ripples on it; in a wind they travel downwind, in a calm they stand
  const double from    = backdrop.windFrom * double(scene::kDegree);
  const double heading = std::atan2(-std::cos(from), -std::sin(from));  // toward: x, z
  g.sea                = glm::vec4(float(backdrop.waves), float(scene::Backdrop::kSeaRipples * backdrop.waves),
                                   moves(backdrop, world) ? float(m_seconds) : 0.0f, m_eyeWater);
  g.waterWay           = glm::vec4(float(std::cos(heading)), float(std::sin(heading)), float(heading), 0.0f);
  g.planet             = glm::vec4(glm::vec3(world->centre), float(world->radius));
  g.planetAlbedo       = glm::vec4(world->albedo, 1.0f);
  g.waterMaterial      = world->waterMaterial;
  g.groundMaterial     = world->groundMaterial;

  // the bodies, where the figures (the scene's origin, on its floor) see them
  const glm::dvec3 origin(0.0, world->floor, 0.0);
  const size_t     count = bodiesSeen ? std::min(backdrop.bodies.size(), size_t(shaderio::kWorldBodies)) : 0;
  g.bodyCount            = uint32_t(count);
  world::light::Sky sky;
  for(size_t i = 0; i < count; ++i) {
    const scene::BackdropBody& b      = backdrop.bodies[i];
    const glm::dvec3           centre = origin + b.direction() * (b.distanceKm * kMetresAKm);
    const glm::vec3            colour = scene::linearFromSrgb(b.color);
    const int                  kind   = b.kind == scene::BackdropBody::Kind::Gas ? 1 : 0;
    g.bodyPlace[i]                    = glm::vec4(glm::vec3(centre), float(b.radiusKm * kMetresAKm));
    g.bodyLook[i]                     = glm::vec4(colour, float(kind));
    sky.bodies.push_back({.centre = centre, .radius = b.radiusKm * kMetresAKm, .color = colour, .kind = kind});
  }
  // what lights each one's dark side: the others' sunlit faces and the planet's, summed again only when
  // the sun or a body moved
  const Summed now{.bodies = std::vector<scene::BackdropBody>(backdrop.bodies.begin(), backdrop.bodies.begin() + ptrdiff_t(count)),
                   .toSun     = sun.direction(),
                   .sunRadius = sun.halfAngle(),
                   .centre    = world->centre,
                   .radius    = world->radius,
                   .albedo    = world->albedo};
  if(!m_hasSummed || !(now == m_summed)) {
    m_summed    = now;
    m_hasSummed = true;
    m_fill.fill(glm::vec4(0.0f));
    sky.planetCentre     = world->centre;
    sky.planetRadius     = world->radius;
    sky.planetAlbedo     = world->albedo;
    sky.toSun            = glm::dvec3(sun.direction());
    sky.sunAngularRadius = std::max(double(sun.halfAngle()), 1e-6);
    for(size_t i = 0; i < count; ++i)
      for(size_t k = 0; k < count; ++k) {
        const int source = k == i ? -1 : int(k);
        m_fill[i * shaderio::kWorldBodies + k] =
            glm::vec4(world::light::faceLight(sky, nullptr, source, sky.bodies[i].centre, kFillSteps).light, 0.0f);
      }
  }
  for(size_t f = 0; f < m_fill.size(); ++f)
    g.bodyFill[f] = m_fill[f];
  return g;
}

}  // namespace fv::render
