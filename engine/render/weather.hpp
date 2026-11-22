#pragma once

#include "engine/render/shaders/weather_io.h"
#include "engine/scene/math.hpp"
#include "engine/scene/surroundings.hpp"

#include <nvvk/resource_allocator.hpp>
#include <nvvk/resources.hpp>

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace fv::scene {
struct WaterTables;
}

namespace fv::render {

/// The skin's water tables (scene::WaterTables) as the path tracer reads them (shaders/water.h.slang): one
/// buffer of its grids, cells, refs and items one after another, and where each starts in it
struct PackedWater {
  std::vector<std::byte> bytes;
  VkDeviceSize           cells = 0, refs = 0, items = 0;  ///< offsets, bytes
  uint32_t               grids = 0;                       ///< one a material
};
/// `tables` packed, the GPU's structures (shaderio::WaterGrid, WaterItem) each aligned as the shader reads them
PackedWater packedWater(const scene::WaterTables& tables);

/// Where the skin's water of the scene drawn is on the GPU (GpuScene's), as PathWeather points at it
struct WaterAddresses {
  VkDeviceAddress grids = 0, cells = 0, refs = 0, items = 0;
  uint32_t        count = 0;  ///< grids: one a material of the scene drawn; 0 none
};

/// The rain as the rain pass has it this frame (RainPass): its clock, the slant of its fall, and its shelter
/// map (none: open everywhere)
struct RainNow {
  float           time = 0.0f;  ///< seconds of falling
  glm::vec2       shear{0.0f};
  glm::vec2       shelterCentre{0.0f};
  VkDeviceAddress shelter = 0;
};

/// What the frame's weather is made of beside the surroundings
struct WeatherInputs {
  scene::Bounds bounds;            ///< the scene's, which the haze fills a sphere round and the ground lies under
  bool          hasScene = false;  ///< there is a scene: an empty stage's ground stands at 0
  /// The floor is drawn: none where land stands round the scene (a planet's ground, a meadow's), which takes
  /// its place with its own water, so no wet floor, body of water or shadow catcher is drawn there either
  bool      floor = true;
  glm::vec3 eye{0.0f};  ///< the camera's, which the haze's sphere holds
  /// Where the scene's lamps stand (its lights but its directional ones), which the haze's sphere reaches
  std::span<const glm::vec3> lamps;
  WaterAddresses             water;
  RainNow                    rain;
};

/// The haze's least radius round the scene, metres, and the share over it that keeps the eye strictly in it
/// (the old renderer's fillHaze)
inline constexpr float kHazeSphereSlack  = 1.01f;
inline constexpr float kHazeSphereMargin = 1e-3f;
/// A still's haze picks its light among this many candidates (the old renderer's hazeCandidates)
inline constexpr uint32_t kHazeCandidates = 4;
/// The haze's patches: a quarter of the scene's radius across, from half a metre to eight (the old
/// renderer's hazePatchSize)
inline constexpr float kHazePatchShare    = 0.25f;
inline constexpr float kHazeSmallestPatch = 0.5f;
inline constexpr float kHazeLargestPatch  = 8.0f;
/// The shadow catcher's darkness (the old renderer's shadowCatcherDarkness default): its strength is from
/// 0.6 of the light caught at 0 to all of it at 1
inline constexpr float kCatcherDarkness = 0.6f;
inline constexpr float kCatcherLeast    = 0.6f;
/// The way the ground's water's waves travel with no wind (the old renderer's GROUND_SWELL_WIND), radians
/// from +x toward +z
inline constexpr float kStillWaterHeading = 0.52f;

/// The ground's height under a scene's `bounds`: at its lowest point (none: 0, the empty stage's)
float groundHeightOf(const scene::Bounds& bounds, bool hasScene);

/// The weather the path tracer reads for `surroundings` (shaderio::PathWeather): the haze's sphere round the
/// scene, its lamps and the eye, its extinction from its visibility (Koschmieder's) and its shape; the
/// ground's water by its mode (the floor's wet, the body of water's depth and waves, the catcher); the rain
/// where it lands (how wet, its puddles, its clock and shelter); and the skin's water
shaderio::PathWeather pathWeather(const scene::Surroundings& surroundings, const WeatherInputs& in);

/// Whether the path tracer has any weather to read (pathWeather's): none and the frame's pointer is none
bool hasWeather(const shaderio::PathWeather& weather);

/// The buffer this frame's PathWeather is written into, after the last frame's has read it
class WeatherBuffer {
public:
  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] std::string init(nvvk::ResourceAllocator& alloc);
  void                      deinit();
  /// Records `weather` written into the buffer, between the reads of the frames before and those after
  void            record(VkCommandBuffer cmd, const shaderio::PathWeather& weather) const;
  VkDeviceAddress address() const { return m_buffer.address; }

private:
  nvvk::ResourceAllocator* m_alloc = nullptr;
  nvvk::Buffer             m_buffer;
};

}  // namespace fv::render
