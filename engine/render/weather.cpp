#include "engine/render/weather.hpp"

#include "engine/render/shaders/ground_water.h"
#include "engine/render/shaders/haze.h"
#include "engine/render/shaders/rain.h"
#include "engine/scene/math.hpp"
#include "engine/scene/skin_rain.hpp"

#include <nvvk/barriers.hpp>
#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>

namespace fv::render {

namespace {
static_assert(sizeof(shaderio::WaterGrid) == 48, "WaterGrid's layout is the shader's");
static_assert(sizeof(shaderio::WaterItem) == 48, "WaterItem's layout is the shader's");
static_assert(offsetof(shaderio::PathWeather, rainShelter) == 112, "PathWeather's layout is the shader's");
static_assert(sizeof(shaderio::PathWeather) == 160, "PathWeather's layout is the shader's");
static_assert(shaderio::kWaterTakes == scene::WaterTables::kTakes && shaderio::kWaterKeepsDry == scene::WaterTables::kKeepsDry,
              "the water's flags are the scene's");
// what the packed water's arrays start at: a structure's own alignment, the widest of them
constexpr VkDeviceSize kWaterAlignment = 16;

VkDeviceSize alignedUp(VkDeviceSize bytes) {
  return (bytes + kWaterAlignment - 1) / kWaterAlignment * kWaterAlignment;
}
}  // namespace

PackedWater packedWater(const scene::WaterTables& tables) {
  PackedWater out;
  out.grids                = uint32_t(tables.grids.size());
  const VkDeviceSize grids = tables.grids.size() * sizeof(shaderio::WaterGrid);
  out.cells                = alignedUp(grids);
  const VkDeviceSize cells = tables.cells.size() * sizeof(glm::uvec2);
  out.refs                 = alignedUp(out.cells + cells);
  const VkDeviceSize refs  = tables.refs.size() * sizeof(uint32_t);
  out.items                = alignedUp(out.refs + refs);
  const VkDeviceSize items = tables.items.size() * sizeof(shaderio::WaterItem);
  out.bytes.assign(size_t(alignedUp(out.items + items)), std::byte{0});
  for(size_t i = 0; i < tables.grids.size(); ++i) {
    const scene::WaterTables::Grid& g = tables.grids[i];
    const shaderio::WaterGrid       gpu{.uvMin      = g.uvMin,
                                        .cellsPerUv = g.cellsPerUv,
                                        .width      = g.width,
                                        .height     = g.height,
                                        .firstCell  = g.firstCell,
                                        .damp       = g.damp,
                                        .flags      = g.flags};
    std::memcpy(out.bytes.data() + i * sizeof(gpu), &gpu, sizeof(gpu));
  }
  if(!tables.cells.empty())
    std::memcpy(out.bytes.data() + out.cells, tables.cells.data(), size_t(cells));
  if(!tables.refs.empty())
    std::memcpy(out.bytes.data() + out.refs, tables.refs.data(), size_t(refs));
  for(size_t i = 0; i < tables.items.size(); ++i) {
    const scene::WaterItem& item = tables.items[i];
    const shaderio::WaterItem gpu{.toTangent = glm::vec4(item.toTangent[0], item.toTangent[1], item.toTangent[2], item.toTangent[3]),
                                  .a      = glm::vec2(item.a[0], item.a[1]),
                                  .b      = glm::vec2(item.b[0], item.b[1]),
                                  .radius = item.radius,
                                  .height = item.height};
    std::memcpy(out.bytes.data() + out.items + i * sizeof(gpu), &gpu, sizeof(gpu));
  }
  return out;
}

float groundHeightOf(const scene::Bounds& bounds, bool hasScene) {
  return hasScene && !bounds.empty() ? bounds.min.y : 0.0f;
}

shaderio::PathWeather pathWeather(const scene::Surroundings& s, const WeatherInputs& in) {
  shaderio::PathWeather w{};
  using Mode         = scene::Ground::Mode;
  const bool  ground = s.ground.mode != Mode::Off && in.floor;
  const float floor  = groundHeightOf(in.bounds, in.hasScene);
  const bool  water  = ground && s.ground.mode == Mode::Water && s.ground.depthM > 0.0f;
  const float waterTop =
      floor + (water ? std::clamp(s.ground.depthM, scene::Ground::kShallowestM, scene::Ground::kDeepestM) : 0.0f);

  // the haze: round the scene's bounds, its lamps and the eye, so the eye is in it and a lamp's beam reaches
  // the scene inside it, and nothing beyond: the sky is seen through as much haze as the scene holds
  const scene::Haze& haze = s.haze;
  if(haze.on && haze.visibilityM > 0.0f) {
    glm::vec3 centre = in.eye;
    float     radius = 0.0f;
    float     lowest = in.eye.y;
    if(in.hasScene && !in.bounds.empty()) {
      centre = in.bounds.center();
      radius = in.bounds.radius();
      lowest = in.bounds.min.y;
    }
    for(const glm::vec3& lamp : in.lamps)
      radius = std::max(radius, glm::distance(lamp, centre));
    radius           = std::max(radius, glm::distance(in.eye, centre));
    w.hazeSphere     = glm::vec4(centre, radius * kHazeSphereSlack + kHazeSphereMargin);
    w.hazeExtinction = shaderio::hazeExtinctionFromVisibility(std::max(haze.visibilityM, scene::Haze::kLeastM));
    w.hazeAnisotropy = std::clamp(haze.glow, -scene::Haze::kMostGlow, scene::Haze::kMostGlow);
    w.hazeCandidates = kHazeCandidates;
    // uneven: the floor is the ground's (a body of water's surface over it), or the scene's lowest point
    w.hazeFloor        = ground ? waterTop : lowest;
    w.hazeInvHeight    = haze.heightM > 0.0f ? 1.0f / haze.heightM : 0.0f;
    w.hazePatches      = std::clamp(haze.patches, 0.0f, 1.0f);
    w.hazeInvPatchSize = 1.0f / std::clamp(kHazePatchShare * radius, kHazeSmallestPatch, kHazeLargestPatch);
  }

  // the ground's water: a shadow catcher is no surface to wet
  if(ground) {
    w.groundWet     = s.ground.mode == Mode::Floor ? std::clamp(s.ground.wet, 0.0f, 1.0f) : 0.0f;
    w.groundRipples = std::clamp(s.ground.ripples, 0.0f, 1.0f);
    w.waterDepth    = water ? waterTop - floor : 0.0f;
    w.waterWaves    = std::clamp(s.ground.waves, 0.0f, 1.0f);
    if(s.ground.mode == Mode::Catcher)
      w.flags |= shaderio::kWeatherCatcher;
    if(water)
      w.flags |= shaderio::kWeatherWater;
  }
  // (still: the land round the scene drives its water's waves, the World tab's wind)
  w.waterTime       = 0.0f;
  w.waterHeading    = kStillWaterHeading;
  w.catcherStrength = kCatcherLeast + (1.0f - kCatcherLeast) * kCatcherDarkness;

  // the rain where it lands
  const float rate = s.rain.rate();
  if(rate > 0.0f) {
    w.rainRate          = rate;
    w.rainWet           = shaderio::rainWetness(rate);
    w.rainPuddles       = shaderio::rainPuddleShare(rate);
    w.rainTime          = in.rain.time;
    w.rainShear         = in.rain.shear;
    w.rainShelterCentre = in.rain.shelterCentre;
    w.rainShelter       = in.rain.shelter;
  }

  // the skin's water and what each material takes of the rain
  w.waterGrids     = in.water.grids;
  w.waterCells     = in.water.cells;
  w.waterRefs      = in.water.refs;
  w.waterItems     = in.water.items;
  w.waterGridCount = in.water.count;
  return w;
}

bool hasWeather(const shaderio::PathWeather& w) {
  return w.hazeExtinction > 0.0f || w.groundWet > 0.0f || w.flags != 0 || w.rainRate > 0.0f || w.waterGridCount > 0;
}

std::string WeatherBuffer::init(nvvk::ResourceAllocator& alloc) {
  m_alloc = &alloc;
  if(const VkResult r = alloc.createBuffer(m_buffer, sizeof(shaderio::PathWeather),
                                           VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT
                                               | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT);
     r != VK_SUCCESS)
    return std::format("The weather's buffer could not be made ({}).", string_VkResult(r));
  return {};
}

void WeatherBuffer::deinit() {
  if(m_alloc)
    m_alloc->destroyBuffer(m_buffer);
  m_buffer = {};
  m_alloc  = nullptr;
}

void WeatherBuffer::record(VkCommandBuffer cmd, const shaderio::PathWeather& weather) const {
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                         VK_ACCESS_2_SHADER_STORAGE_READ_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
  vkCmdUpdateBuffer(cmd, m_buffer.buffer, 0, sizeof(weather), &weather);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}

}  // namespace fv::render
