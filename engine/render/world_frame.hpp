#pragma once

#include "engine/render/shaders/world_io.h"
#include "engine/scene/backdrop.hpp"
#include "engine/scene/surroundings.hpp"
#include "engine/scene/world_draw.hpp"

#include <glm/glm.hpp>

#include <array>
#include <vector>

namespace fv::render {

/// A planet's part of a frame (shaderio::GpuWorld): its sea's sphere and how it runs, the water the eye is
/// in, its lakes' material, and the bodies in its sky where the figures see them, with what lights their
/// dark sides (world/body_light.hpp, summed again only when the sun or the bodies move). The render
/// thread's.
class WorldFrame {
public:
  /// The water's clock wraps round after this long, seconds, so a float keeps its time fine (once a wrap the
  /// waves are others from one frame to the next: the old renderer's kWaterClockWrap)
  static constexpr double kClockWrap = 1024.0;
  /// The eye's water is looked up again once it has gone this far, metres: a hand's breadth
  static constexpr float kEyeStep = 0.1f;
  /// How finely a body's face is summed for the light on the others' dark sides: steps across it
  static constexpr int kFaceSteps = 6;
  /// Where land round the scene starts and ends giving way to the physical sky's own ground, as shares of its
  /// reach (the old renderer's kLandFadeFrom and kLandFadeTo: from 4.8 km to 7.7 km of a meadow's 8): the
  /// two are the same air summed differently, a march to the land and the tables' whole ray past it, and
  /// would meet at a line
  static constexpr float kLandFadeFrom = 0.6f;
  static constexpr float kLandFadeTo   = 0.96f;

  /// Whether the water moves: a planet stands under the scene and the wind blows over it
  static bool moves(const scene::Backdrop& backdrop, const scene::WorldDraw* world);
  /// The land round the scene as the physical sky sees it (GpuWorld::land): where `world`'s ground gives way to
  /// the sky's, and how many metres of air a metre of it counts for (the backdrop's air over land; once over a
  /// planet's ground and the scene's own, the old app's rule)
  static glm::vec4 landOf(const scene::Backdrop& backdrop, const scene::WorldDraw* world);
  /// `frame` with its shadow rays meeting what may cast no shadow (a planet's grass) only when `grassShadows`
  static shaderio::GpuWorld withShadows(shaderio::GpuWorld frame, bool grassShadows);
  /// Whether the sky has the planet's other bodies in it (the old renderer's skyHasWorld): the physical
  /// sky's alone, whose sun's disk they cover and whose air they are seen through. Under a studio, a
  /// photograph or a colour none is seen, nor dims the sun: the same scene file drew none there.
  template <class Environment>
  static bool skyHasWorld(const Environment& environment) {
    // (the physical sky is the sky lane's Source::Sky: until the two meet there is none, and no body shows)
    if constexpr(requires { Environment::Source::Sky; })
      return environment.source == Environment::Source::Sky;
    else
      return false;
  }
  /// The water's moment goes on by `seconds` (a frame's, while it moves)
  void advance(double seconds);
  /// What a frame draws of the planet `world` (none: no planet; land round the scene has none but its
  /// landOf) the backdrop `backdrop` describes, lit by `sun`, seen from `eye`; its bodies where the sky has
  /// them (`bodiesSeen`: skyHasWorld), else none, lit from the sun's way (GpuWorld::bodySun; what their light
  /// is scaled by is the renderer's)
  shaderio::GpuWorld frame(const scene::Backdrop& backdrop, const scene::WorldDraw* world, const scene::Sun& sun, const glm::vec3& eye, bool bodiesSeen);

private:
  /// What the bodies' light was last summed for
  struct Summed {
    std::vector<scene::BackdropBody> bodies;
    glm::vec3                        toSun{0.0f};
    float                            sunRadius = 0.0f;
    glm::dvec3                       centre{0.0};
    double                           radius = 0.0;
    glm::vec3                        albedo{0.0f};
    bool                             operator==(const Summed&) const = default;
  };

  double                                                                 m_seconds = 0.0;
  Summed                                                                 m_summed;
  bool                                                                   m_hasSummed = false;
  std::array<glm::vec4, shaderio::kWorldBodies * shaderio::kWorldBodies> m_fill{};
  glm::vec3                                                              m_eyeFor{1.0e30f};
  const scene::WorldDraw*                                                m_eyeWorld = nullptr;
  float                                                                  m_eyeWater = shaderio::kNoWorldWater;
};

}  // namespace fv::render
