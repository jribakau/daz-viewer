#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>

namespace fv::scene {

/// What the renderer draws of a planet that stands under the scene (scene::Backdrop's planet, made by
/// world::make), or of land round it (`land`), beyond its ground and inland water, which are a RenderScene's parts: its sea, the sphere
/// at its level that a ray meets by itself (shaders/world_sea.h), and what the sky's bodies and the light
/// round it need of it. Made by the session with the scene it rides on (RenderScene::world); the look of
/// it the stage's backdrop gives (its waves, wind, bodies).
struct WorldDraw {
  /// No water over a point: the inland water's level a point is in (waterAt) where it is in none
  static constexpr double kNoWater = -1.0e30;
  /// The materials' index for none
  static constexpr uint32_t kNoMaterial = 0xFFFFFFFFu;

  glm::dvec3 centre{0.0};   ///< the planet's centre in the scene
  double     floor  = 0.0;  ///< the height of the figures' floor at the scene's origin, where the planet is level
  double     radius = 0.0;  ///< from its centre to its sea's level, metres
  /// Its lakes' and rivers' surfaces' material, of the scene's: a hit of it is the water's surface, met as
  /// the sea's is; and its ground's, whose colour is its vertices'
  uint32_t  waterMaterial  = kNoMaterial;
  uint32_t  groundMaterial = kNoMaterial;
  glm::vec3 albedo{0.1f};  ///< what it reflects seen whole, linear: the light it gives the bodies' dark sides
  /// The level over the sea of the lake or the river a scene point is in, metres, kNoWater for none (over
  /// dry ground, over the sea, or over water it is not under): where a camera's paths start, which no
  /// sphere says. Any thread; may be empty.
  std::function<double(const glm::dvec3& point)> waterAt;
  /// Land round the scene (a meadow, a forest: the plants'), not a planet: its own ground in the floor's
  /// place, and no sea (its radius 0)
  bool land = false;
  /// Land's: how far from the scene's origin its ground reaches, metres (plants::kLandsEnd), past which the
  /// physical sky's own ground is seen; 0 for a planet's, which has no end
  double reach = 0.0;
};

}  // namespace fv::scene
