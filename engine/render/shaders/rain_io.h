// What the rain pass (render/rain_pass.*, shaders/rain.slang) and its C++ share: the drops falling in the air,
// drawn over the light the develop pass takes (the old renderer's rain_io.h.slang). Every field is 4 or 8
// bytes wide or a float4, laid out so the C++ and the shader's buffer layouts agree (rain_pass.cpp checks them).
#ifndef FV_RAIN_IO_H
#define FV_RAIN_IO_H

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <cstdint>
namespace fv::render::shaderio {
using float2   = glm::vec2;
using float3   = glm::vec3;
using float4   = glm::vec4;
using float4x4 = glm::mat4;
using int4     = glm::ivec4;
#ifndef FV_ADDRESS
#define FV_ADDRESS(T) uint64_t
#endif
#else
#ifndef FV_ADDRESS
#define FV_ADDRESS(T) T*
#endif
#endif

/// The compute passes' work groups: an image's, a cell's slots' (rainCull, rainSplash) and the light table's
static const uint32_t kRainGroupSide  = 16;
static const uint32_t kRainCullGroup  = 64;
static const uint32_t kRainLightGroup = 128;
/// The drops drawn a frame at most
static const uint32_t kRainMostStreaks = 262144;

/// A drop drawn this frame, as rainCull leaves it for the draw
struct RainStreak {
  float4 ends;   ///< where its streak starts and ends on screen, pixels from the middle (x, y, x, y)
  float4 depth;  ///< the two ends' distances along the view, metres, and their clip w (z, w, z, w)
  float4 light;  ///< its light, in the light's units; w the time it spends over a point of its streak, of the shutter's
  float4 width;  ///< its width at the two ends, pixels
};

/// One frame's rain, written by the C++ each frame
struct RainFrame {
  float4   eye;      ///< xyz the eye, metres; w seconds of falling
  float4   forward;  ///< the camera's ray frame (scene::RayFrame), as the path tracer's: the drops are seen by it
  float4   right;
  float4   up;
  float2   shear;          ///< rainShear(wind)
  float2   wind;           ///< m/s, x and z
  float2   viewport;       ///< the light's size, pixels
  float2   shelterCentre;  ///< where the shelter map's middle is on the sheared ground
  float2   splashCentre;   ///< where the splashes' square is centred on the sheared ground
  float    cellSize;       ///< metres
  float    chance;         ///< of each of a cell's slots holding a drop
  float    shutter;        ///< seconds: a streak is a drop's fall over it
  uint32_t slotCount;      ///< drops a cell at most (not `slots`: a Qt keyword)
  float    rate;           ///< mm/h
  uint32_t seed;
  float    focal;         ///< pixels a metre at a metre: the camera's
  float    shelterTop;    ///< the height the shelter map's rays start from
  float    minDistance;   ///< nearer drops are not drawn (they'd fill the frame, out of focus)
  float    maxDistance;   ///< nor farther ones (their streaks are under a pixel: the haze)
  float    minCoverage;   ///< a fainter drop is drawn at a chance of its coverage over this, that much stronger
  float    splashChance;  ///< of a splash cell's slot holding a splash
  uint32_t splashSlots;   ///< a splash cell's slots
  float groundHeight;  ///< where drops land that nothing in the scene stops: the floor's, or its water's; kRainShelterOpen none
  float    splashReach;  ///< how far out splashes are drawn, metres
  float    lightScale;   ///< what the light is kept multiplied by (PathFrame::lightScale)
  uint32_t cellCount;    ///< of `cells`
  uint32_t pad0;
  FV_ADDRESS(int4) cells;          ///< the cells drawn (x, y, z), `slotCount` drops each
  FV_ADDRESS(float4) light;        ///< the light table: kRainLightWidth x kRainLightHeight, written by rainLight
  FV_ADDRESS(float) shelter;       ///< the shelter map, kRainShelterSize squared, written by rainShelter
  FV_ADDRESS(RainStreak) streaks;  ///< the drops drawn, kRainMostStreaks at most, written by rainCull
  FV_ADDRESS(uint32_t) drawArgs;   ///< the draw's VkDrawIndirectCommand: rainCull counts the drops into its instances
  FV_ADDRESS(float) depth;         ///< the distance along the view to what the camera sees at each pixel (rainDepth)
  FV_ADDRESS(GpuPart) parts;  ///< the scene's part table and materials, for the depth pass's cut-outs; none: no scene
  FV_ADDRESS(GpuMaterial) materials;
  FV_ADDRESS(PathFrame) pathFrame;  ///< the path tracer's frame: the environment, the sun and the sky they are lit by
};

/// The rain pass's push constants: where this frame's RainFrame is, and the dispatch's size (the light's, the
/// light table's, or the shelter map's)
struct RainPush {
  FV_ADDRESS(RainFrame) frame;
  uint32_t width;
  uint32_t height;
  float    lightShare;  ///< rainCompose: how much of the light is the still's, the rest Ray Reconstruction's
  uint32_t firstRow;    ///< rainDepth: the first of the rows it traces (a large picture's, a band a dispatch)
};

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
