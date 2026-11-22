// A planet under the scene as the path tracer reads it each frame (PathFrame::world): its sea, the
// sphere at its level, its lakes' and rivers' material, the water's motion in the wind, and the other
// bodies in its sky (render/world_frame.cpp fills it; shaders/world_sea.h and world_sky.h read it). Every
// field is 4 bytes wide or a float4, so the C++ and the shader's layouts agree.
#ifndef FV_WORLD_IO_H
#define FV_WORLD_IO_H

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <cstdint>
namespace fv::render::shaderio {
using float4 = glm::vec4;
#endif

/// As many bodies as a planet's sky holds (scene::Backdrop::kMostBodies)
static const uint32_t kWorldBodies = 4;
/// GpuWorld::sea's w for an eye in no lake or river
static const float kNoWorldWater = -1.0e30F;
/// GpuWorld's material indices for none
static const uint32_t kNoWorldMaterial = 0xFFFFFFFFu;
/// A TLAS instance's mask bits: every ray of the path tracer's (all of them), and what may cast no shadow (a
/// planet's grass: scene::Placement::shadowless), which a shadow ray leaves out unless its shadows are asked
/// for (GpuWorld::shadowMask)
static const uint32_t kWorldAllInstances   = 0xFFu;
static const uint32_t kWorldShadowlessMask = 0x04u;

struct GpuWorld {
  /// xyz: the point of the sea's surface straight up (+y) from the planet's centre, which keeps a float's
  /// precision by the scene; w: the sea's radius, metres; 0: no planet stands
  float4 seaTop;
  /// x: its swell, 0 still to 1 (the backdrop's waves); y: the ripples on it; z: the water's moment,
  /// seconds (0 in a calm); w: the level over the sea of the lake or river the eye is in, kNoWorldWater none
  float4 sea;
  /// xy: the way the waves go, x and z (downwind); z: that heading, radians round from +x toward +z; w: unused
  float4 waterWay;
  float4 planet;                   ///< xyz: the planet's centre; w: its radius, metres (what shades the bodies)
  float4 planetAlbedo;             ///< rgb: what it reflects seen whole, linear (what lights the bodies' dark sides)
  float4 bodyPlace[kWorldBodies];  ///< xyz: a body's centre; w: its radius, metres
  float4 bodyLook[kWorldBodies];   ///< rgb: its colour, linear; w: what it is made of (kWorldBodyRock, kWorldBodyGas)
  /// What lights each body's dark side, against the sun's irradiance: [lit * kWorldBodies + source], the
  /// source body's light on the lit one's centre; the lit body's own slot is the planet's
  float4 bodyFill[kWorldBodies * kWorldBodies];
  /// xyz: toward the sun, which lights the bodies (the physical sky's light may be the moon's); w: 1 where their
  /// sunlight is the physical sky's sun above its air times bodySunlight (world_path.h's worldBodySunlight), 0
  /// where it is bodySunlight itself
  float4 bodySun;
  /// rgb: the sun's light on the bodies, or what scales the physical sky's sun to it (bodySun's w), in the frame's
  /// units: the sun's strength, the environment's intensity and the light mix's sun; w: unused
  float4 bodySunlight;
  /// The land round the scene (a meadow's, a forest's) as the physical sky sees it: x and y, how far from the
  /// scene's origin its ground starts and ends giving way to what the sky draws past it (metres; 0 and 0: it
  /// never ends, a planet's or none); z, how many metres of air a metre of it counts for (the backdrop's air
  /// over land; 1 over a planet's ground and the scene's own: the old renderer's aerialPerspectiveScale); w: unused
  float4   land;
  uint32_t waterMaterial;   ///< the lakes' and rivers' material, of the scene's; kNoWorldMaterial for none
  uint32_t groundMaterial;  ///< the ground's, whose colour is its vertices'
  uint32_t bodyCount;
  uint32_t shadowMask;  ///< the instances a shadow ray meets: kWorldAllInstances, or that but kWorldShadowlessMask
};

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
