// What the path tracer reads of the weather each frame (PathFrame::weather, render/weather.hpp): the haze
// in the air, the ground's water (the floor's wet, a body of water, the shadow catcher), the rain where it
// lands (how wet it leaves what it reaches, its puddles, its shelter map), and the water the rain left on
// the figures' skin (WaterGrid, one a material: shaders/water.h.slang). Every field is 4 or 8 bytes wide
// or a float4, laid out so the C++ and the shader's buffer layouts agree (render/weather.cpp checks them).
#ifndef FV_WEATHER_IO_H
#define FV_WEATHER_IO_H

#ifdef __cplusplus
#include <glm/glm.hpp>

#include <cstdint>
namespace fv::render::shaderio {
using float2 = glm::vec2;
using float4 = glm::vec4;
using uint2  = glm::uvec2;
#ifndef FV_ADDRESS
#define FV_ADDRESS(T) uint64_t
#endif
#else
#ifndef FV_ADDRESS
#define FV_ADDRESS(T) T*
#endif
#endif

/// WaterGrid::flags: the material is a figure's skin or nails, which its rain's water lies on
static const uint32_t kWaterTakes = 1u;
/// WaterGrid::flags: the rain in the air doesn't soak it (skin, an eye, what light goes into): it gets
/// glossier where wet, but no darker
static const uint32_t kWaterKeepsDry = 2u;

/// The water on a material's surface (scene::WaterTables::Grid): a grid over the texture coordinates its
/// domes reach (`width` 0: none), each cell a run of WaterRefs; how damp it is all over; its kWater flags
struct WaterGrid {
  float2   uvMin;
  float2   cellsPerUv;
  uint32_t width;
  uint32_t height;
  uint32_t firstCell;
  float    damp;
  uint32_t flags;
  uint32_t pad0;
  uint32_t pad1;
  uint32_t pad2;
};

/// A dome of water on the skin (scene::WaterItem): from `a` to `b` in its texture coordinates (a bead
/// where they are one), `toTangent` taking an offset in them to metres along its tangent and bitangent
/// (rows: xy, zw), its radius and its height over the skin, metres
struct WaterItem {
  float4 toTangent;
  float2 a;
  float2 b;
  float  radius;
  float  height;
  float  pad0;
  float  pad1;
};

/// PathWeather::flags: the ground is the shadow catcher (the shadows alone over the background)
static const uint32_t kWeatherCatcher = 1u;
/// PathWeather::flags: the ground is a floor under a body of water `waterDepth` deep
static const uint32_t kWeatherWater = 2u;

/// What the path tracer reads of the weather each frame (render::Weather writes it)
struct PathWeather {
  /// The haze (haze.h.slang): the sphere it fills (xyz its centre, w its radius; 0: no haze), its
  /// extinction at the floor per metre, its phase function's anisotropy, the floor's height, one over the
  /// height it thins over (0: even), how uneven it is and its patches' frequency, per metre
  float4 hazeSphere;
  float  hazeExtinction;
  float  hazeAnisotropy;
  float  hazeFloor;
  float  hazeInvHeight;
  float  hazePatches;
  float  hazeInvPatchSize;
  uint32_t hazeCandidates;  ///< the lights a still's scatter point picks among (HazeReservoir); a moving frame takes one
  uint32_t flags;           ///< kWeather values
  /// The ground's water (ground_water.h.slang): the floor's wet (0 dry; not under water nor the catcher's),
  /// the ripples on it, the body of water's depth over the floor and its waves, the moment they are at and
  /// which way they travel, radians from +x toward +z
  float groundWet;
  float groundRipples;
  float waterDepth;
  float waterWaves;
  float waterTime;
  float waterHeading;
  /// The shadow catcher's strength: how much of the light it catches it darkens by (groundCatcherStrength)
  float catcherStrength;
  /// The rain where it lands (rain.h): its rate, mm/h (0: none), how wet it leaves what it reaches, the
  /// share of the puddles flat ground can hold that it holds, its clock, seconds
  float  rainRate;
  float  rainWet;
  float  rainPuddles;
  float  rainTime;
  float  pad0;
  float2 rainShear;               ///< how far a drop drifts sideways a metre it falls (rainShear)
  float2 rainShelterCentre;       ///< where the shelter map's middle is on the sheared ground
  FV_ADDRESS(float) rainShelter;  ///< the shelter map, RAIN_SHELTER_SIZE squared; none: open everywhere
  /// The water on the skin and what of the rain each material takes (WaterGrid, one a material of the scene
  /// drawn), and the cells, refs and items they point into; none: no material has any
  FV_ADDRESS(WaterGrid) waterGrids;
  FV_ADDRESS(uint2) waterCells;
  FV_ADDRESS(uint32_t) waterRefs;
  FV_ADDRESS(WaterItem) waterItems;
  uint32_t waterGridCount;
  uint32_t pad1;
};

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
