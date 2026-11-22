#include "engine/render/sky.hpp"

#include "engine/render/device.hpp"
#include "engine/render/images.hpp"
#include "engine/render/night_stars.hpp"
#include "engine/render/sky_atmosphere.hpp"
#include "engine/render/sky_images.hpp"
#include "engine/scene/math.hpp"

#include "sky_bake.slang.h"  // the field's SPIR-V, compiled from Slang at build time

#include <nvutils/logger.hpp>
#include <nvvk/barriers.hpp>
#include <nvvk/commands.hpp>
#include <nvvk/mipmaps.hpp>

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <cstring>
#include <format>
#include <mutex>
#include <vector>

namespace fv::render {

namespace {
constexpr VkFormat kLightingFormat = VK_FORMAT_R32G32B32A32_SFLOAT;  // HDR light, as the environment is taken
// a stand-in's texels: no light, no clouds (all the sky let through), the sun's light let through
constexpr VkClearColorValue kNothing{.float32 = {0.0f, 0.0f, 0.0f, 1.0f}};
constexpr VkClearColorValue kSunlit{.float32 = {1.0f, 1.0f, 1.0f, 1.0f}};
constexpr VkExtent3D        kTexel{1, 1, 1};
// the meter's sums: a pair a cell, then the extras (sky_io.h.slang)
constexpr uint32_t kGridCells  = SKY_GRID_WIDTH * SKY_GRID_HEIGHT;
constexpr size_t   kMeterBytes = sizeof(glm::vec2) * (kGridCells + SKY_METER_EXTRA);
static_assert(SKY_BAKE_WIDTH / SKY_GRID_WIDTH == SKY_GRID_CELL && SKY_BAKE_HEIGHT / SKY_GRID_HEIGHT == SKY_GRID_CELL);
static_assert(SKY_BAKE_GROUP % SKY_GRID_CELL == 0, "a cell's texels lie in one of the bake's workgroups");
static_assert(sizeof(::shaderio::SkyFrame) == 144);
static_assert(sizeof(::shaderio::SkyBakePush) <= 128, "every device takes 128 bytes of push constants");
// the longest a frame counts for as the clouds drift, seconds: a frame after a stall moves them no further
// than one at 10 a second would (the old renderer's kCloudDriftLongestFrame)
constexpr float kLongestDriftFrame = 0.1f;
constexpr float kSecondsPerHour    = 3600.0f;
}  // namespace

bool Sky::sameSky(const scene::Surroundings& a, const scene::Surroundings& b) {
  return a.environment.source == b.environment.source && a.sun == b.sun && a.sky == b.sky
         && atmosphere::groundAlbedo(a.ground) == atmosphere::groundAlbedo(b.ground);
}

VkResult makeSkySetLayout(VkDevice device, VkDescriptorSetLayout& layout) {
  std::vector<VkDescriptorSetLayoutBinding> bindings;
  for(uint32_t b = 0; b < skyset::kBindings; ++b)
    bindings.push_back({.binding = b,
                        .descriptorType = b == skyset::kAtmosphere ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                        .descriptorCount = 1,
                        .stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT});
  const VkDescriptorSetLayoutCreateInfo info{.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                             .bindingCount = uint32_t(bindings.size()),
                                             .pBindings    = bindings.data()};
  return vkCreateDescriptorSetLayout(device, &info, nullptr, &layout);
}

std::string Sky::init(Device& device) {
  m_device            = &device;
  m_alloc             = &device.allocator();
  const VkDevice dev  = device.context().getDevice();
  const auto     fail = [](std::string_view what, VkResult r) {
    return std::format("The sky's {} could not be made ({}).", what, string_VkResult(r));
  };
  if(const VkResult r = makeSkySetLayout(dev, m_setLayout); r != VK_SUCCESS)
    return fail("set layout", r);
  const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, (skyset::kBindings - 1) * kMostSets},
                                        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kMostSets}};
  const VkDescriptorPoolCreateInfo poolInfo{.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                            .maxSets       = kMostSets,
                                            .poolSizeCount = uint32_t(std::size(sizes)),
                                            .pPoolSizes    = sizes};
  if(const VkResult r = vkCreateDescriptorPool(dev, &poolInfo, nullptr, &m_pool); r != VK_SUCCESS)
    return fail("descriptor pool", r);
  if(std::string error = m_tables.init(dev, *m_alloc); !error.empty())
    return error;
  if(std::string error = m_clouds.init(dev, *m_alloc, m_setLayout); !error.empty())
    return error;
  const std::span<const VkDescriptorSetLayout> sets(&m_setLayout, 1);
  const VkDescriptorSetLayoutBinding light{.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1};
  for(auto [pipeline, entry] : {std::pair(&m_bake, "bake"), std::pair(&m_pyramid, "pyramid"), std::pair(&m_pdf, "pdf")})
    if(std::string error = pipeline->init(dev, std::format("sky's {}", entry), std::span(&light, 1),
                                          sizeof(::shaderio::SkyBakePush), sky_bake_slang, sets, entry);
       !error.empty())
      return error;
  for(GpuTimer* timer : {&m_tablesTimer, &m_cloudsTimer, &m_bakeTimer})
    if(std::string error = timer->init(device); !error.empty())
      return error;

  // the stand-ins, and Earth's atmosphere for the uniform block a set takes
  if(const VkResult r = sky::makeSampler(dev, false, false, m_sampler); r != VK_SUCCESS)
    return fail("sampler", r);
  for(auto [image, extent] :
      {std::pair(&m_flat, kTexel), std::pair(&m_unshaded, kTexel), std::pair(&m_volume, VkExtent3D{1, 1, 2})}) {
    if(const VkResult r = sky::makeImage(*m_alloc, *image, extent, kLightingFormat); r != VK_SUCCESS)
      return fail("stand-ins", r);
    image->descriptor.sampler = m_sampler;
  }
  if(const VkResult r = m_alloc->createBuffer(m_noAtmosphere, sizeof(::shaderio::SkyAtmosphereParameters),
                                              VK_BUFFER_USAGE_2_UNIFORM_BUFFER_BIT, VMA_MEMORY_USAGE_AUTO,
                                              VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
     r != VK_SUCCESS)
    return fail("atmosphere", r);
  const ::shaderio::SkyAtmosphereParameters earth = atmosphere::earth();
  std::memcpy(m_noAtmosphere.mapping, &earth, sizeof(earth));
  const VkCommandPool pool = nvvk::createTransientCommandPool(dev, device.queue().familyIndex);
  VkCommandBuffer     cmd  = VK_NULL_HANDLE;
  VkResult            r    = nvvk::beginSingleTimeCommands(cmd, dev, pool);
  if(r == VK_SUCCESS) {
    for(const nvvk::Image* image : {&m_flat, &m_unshaded, &m_volume})
      nvvk::cmdImageMemoryBarrier(cmd, {image->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL});
    sky::clearImage(cmd, m_flat.image, kNothing);
    sky::clearImage(cmd, m_volume.image, kNothing);
    sky::clearImage(cmd, m_unshaded.image, kSunlit);
    nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
    std::lock_guard lock(device.queueLock());
    r = nvvk::endSingleTimeCommands(cmd, dev, pool, device.queue().queue);
  }
  vkDestroyCommandPool(dev, pool, nullptr);
  if(r != VK_SUCCESS)
    return fail("stand-ins' contents", r);
  makeSet();
  return {};
}

void Sky::makeSet() {
  if(m_setsMade == kMostSets)
    return;  // every set there can be is made: nothing more is (ensure makes each part once)
  const VkDescriptorSetAllocateInfo info{.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                         .descriptorPool     = m_pool,
                                         .descriptorSetCount = 1,
                                         .pSetLayouts        = &m_setLayout};
  VkDescriptorSet                   set = VK_NULL_HANDLE;
  if(vkAllocateDescriptorSets(m_device->context().getDevice(), &info, &set) != VK_SUCCESS)
    return;
  const bool                  tables = m_tables.created(), clouds = m_clouds.created();
  const VkDescriptorImageInfo images[] = {
      tables ? m_tables.transmittance() : m_flat.descriptor, tables ? m_tables.scattering() : m_volume.descriptor,
      tables ? m_tables.singleMie() : m_volume.descriptor,   tables ? m_tables.irradiance() : m_flat.descriptor,
      clouds ? m_clouds.image() : m_flat.descriptor,         clouds ? m_clouds.preview() : m_flat.descriptor,
      clouds ? m_clouds.shadow() : m_unshaded.descriptor,    clouds ? m_clouds.shafts() : m_unshaded.descriptor};
  const uint32_t               imageBindings[] = {skyset::kTransmittance, skyset::kScattering, skyset::kSingleMie,
                                                  skyset::kIrradiance,    skyset::kClouds,     skyset::kCloudsPreview,
                                                  skyset::kCloudShadow,   skyset::kCloudShafts};
  const VkDescriptorBufferInfo atmosphere =
      tables ? m_tables.parameters() : VkDescriptorBufferInfo{.buffer = m_noAtmosphere.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
  std::vector<VkWriteDescriptorSet> writes;
  for(size_t i = 0; i < std::size(images); ++i) {
    VkWriteDescriptorSet write = sampledImage(imageBindings[i], &images[i]);
    write.dstSet               = set;
    writes.push_back(write);
  }
  writes.push_back({.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet          = set,
                    .dstBinding      = skyset::kAtmosphere,
                    .descriptorCount = 1,
                    .descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                    .pBufferInfo     = &atmosphere});
  vkUpdateDescriptorSets(m_device->context().getDevice(), uint32_t(writes.size()), writes.data(), 0, nullptr);
  m_set                = m_setsMade;
  m_sets[m_setsMade++] = set;
}

bool Sky::ensure(VkCommandBuffer cmd, bool clouds) {
  if(!m_made) {
    if(m_failed)
      return false;  // not tried again each frame: once the sky is asked for anew
    const auto  started = std::chrono::steady_clock::now();
    std::string error   = m_tables.create();
    VkResult    r       = VK_SUCCESS;
    if(error.empty()) {
      m_lightingLevels = nvvk::mipLevels(VkExtent2D{SKY_BAKE_WIDTH, SKY_BAKE_HEIGHT});
      r = sky::makeImage(*m_alloc, m_lighting, {SKY_BAKE_WIDTH, SKY_BAKE_HEIGHT, 1}, kLightingFormat, m_lightingLevels);
      constexpr VkBufferUsageFlags2 kAddressed = VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT;
      if(r == VK_SUCCESS)
        r = m_alloc->createBuffer(m_pyramidBuffer, SKY_PYRAMID_FLOATS * sizeof(float), kAddressed);
      if(r == VK_SUCCESS)
        r = m_alloc->createBuffer(m_sunDisk, sizeof(::shaderio::SkySunDisk), kAddressed);
      if(r == VK_SUCCESS)
        r = m_alloc->createBuffer(m_frame, sizeof(::shaderio::SkyFrame), kAddressed | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT);
      if(r == VK_SUCCESS)
        r = m_alloc->createBuffer(m_meter, kMeterBytes, kAddressed, VMA_MEMORY_USAGE_AUTO,
                                  VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT);
      // the night's stars, binned by the sky's grid once: a few hundred kilobytes, read by night alone
      const night::StarTables stars  = night::buildStarTables(night::catalog());
      const auto              upload = [&](nvvk::Buffer& buffer, const void* data, size_t bytes) {
        if(r == VK_SUCCESS)
          r = m_alloc->createBuffer(buffer, bytes, kAddressed, VMA_MEMORY_USAGE_AUTO,
                                    VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
        if(r == VK_SUCCESS)
          std::memcpy(buffer.mapping, data, bytes);
      };
      upload(m_stars, stars.stars.data(), stars.stars.size() * sizeof(::shaderio::NightStar));
      upload(m_starCells, stars.cells.data(), stars.cells.size() * sizeof(::shaderio::NightStarCell));
      if(r != VK_SUCCESS)
        error = std::format("the sky doesn't fit in GPU memory ({})", string_VkResult(r));
    }
    if(error.empty() && r == VK_SUCCESS)
      r = sky::makeLevelView(m_device->context().getDevice(), m_lighting, kLightingFormat, false, m_lightingLevel);
    if(error.empty() && r == VK_SUCCESS)
      r = sky::makeSampler(m_device->context().getDevice(), true, false, m_roundSampler);
    if(error.empty() && r != VK_SUCCESS)
      error = std::format("the sky's field's view could not be made ({})", string_VkResult(r));
    if(!error.empty()) {
      // what was made of it goes (the tables, made whole, stay for the next try)
      LOGW("Renderer: %s: the sky isn't drawn\n", error.c_str());
      releaseField();
      m_failed = true;
      return false;
    }
    m_lighting.descriptor.sampler = m_roundSampler;  // round the horizon, clamped at the poles
    nvvk::cmdImageMemoryBarrier(cmd, {m_lighting.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL});
    m_made = true;
    makeSet();
    LOGI("Renderer: the sky's tables and field made in %.0f ms\n",
         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
  }
  if(clouds && !m_clouds.created() && !m_cloudsFailed) {
    const auto started = std::chrono::steady_clock::now();
    if(std::string error = m_clouds.create(cmd); !error.empty()) {
      LOGW("Renderer: %s: the sky is drawn clear\n", error.c_str());
      m_cloudsFailed = true;  // not tried again each frame: once clouds are asked for anew
      return true;
    }
    makeSet();
    LOGI("Renderer: the sky's clouds made in %.0f ms\n",
         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
  }
  return true;
}

float Sky::sunAngularRadius() const {
  return ::shaderio::SkyAtmosphereParameters{}.sunAngularRadius;
}

Sky::Drawn Sky::record(VkCommandBuffer                       cmd,
                       const scene::Surroundings&            s,
                       std::chrono::steady_clock::time_point now,
                       std::optional<glm::vec3>              land) {
  for(GpuTimer* timer : {&m_tablesTimer, &m_cloudsTimer, &m_bakeTimer})
    timer->poll();
  logTimes();
  if(s.environment.source != scene::Environment::Source::Sky) {
    m_owes         = false;
    m_failed       = false;  // asked for anew, what couldn't be made is tried again
    m_cloudsFailed = false;
    m_last.reset();
    m_lastLand.reset();
    return {};
  }
  const bool cloudy = s.sky.clouds.any();
  if(!cloudy)
    m_cloudsFailed = false;
  if(!ensure(cmd, cloudy))
    return {};
  // what the sky is made of changed: the settled bakes wait for the edits to pause from now; but a sky
  // drawn anew (a file opened, the environment chosen) is no drag, and is made settled at once
  const bool fresh = !m_last;
  if(fresh || !sameSky(*m_last, s) || land != m_lastLand)
    m_lastEdit = now;
  m_last     = s;
  m_lastLand = land;
  // the wind carries the clouds on over the land, by the frame's own length; while it does, every frame
  // is a moving one and the clouds a preview's, as a drag's (the old renderer's cloudDriftStep)
  const bool drifting = cloudy && s.sky.clouds.driftKmh > 0.0f;
  if(drifting && m_driftAt != std::chrono::steady_clock::time_point{}) {
    const float seconds = std::clamp(std::chrono::duration<float>(now - m_driftAt).count(), 0.0f, kLongestDriftFrame);
    const float from    = s.sky.clouds.driftFromDeg * scene::kDegree;
    m_drift -= glm::vec2(std::sin(from), std::cos(from)) * (s.sky.clouds.driftKmh / kSecondsPerHour) * seconds;
  }
  m_driftAt          = now;
  const bool paused  = fresh || now - m_lastEdit >= kSettleAfter;  // the edits: the tables' settled build
  const bool settled = paused && !drifting;                        // and the clouds' full bake
  bool changed = drifting;  // what a frame of its own lights with: a settled bake, after a drag's; clouds that drift

  // the tables: a drag's while the air moves, the settled ones once it rests
  const ::shaderio::SkyAtmosphereParameters params  = atmosphere::of(s, land);
  const atmosphere::Quality                 wanted  = atmosphere::finalQuality(params);
  bool                                      rebuilt = false;
  if(!m_tables.hold(params, wanted) && (paused || !m_tables.hold(params, atmosphere::kPreview))) {
    const atmosphere::Quality quality = paused ? wanted : atmosphere::kPreview;
    changed                           = changed || m_tables.hold(params, atmosphere::kPreview);
    m_tablesTimer.begin(cmd);
    m_tables.record(cmd, params, quality);
    m_tablesTimer.end(cmd);
    m_tablesFinal = paused;
    rebuilt       = true;
  }

  // the clouds, lit from the sky's light: a drag's preview while it or they move, the full bake once they rest
  const scene::SkyLight light   = scene::skyLightOf(s);
  const bool            haveAny = cloudy || m_clouds.baked();
  if(haveAny && m_clouds.created()) {
    const bool same = m_cloudsBaked && *m_cloudsBaked == s.sky.clouds && m_cloudsSun == light.toLight
                      && m_cloudsDrift == m_drift && !rebuilt;
    if(!same || (m_cloudsPreview && settled)) {
      const bool preview = cloudy && !settled;
      changed            = changed || (same && m_cloudsPreview);
      m_cloudsTimer.begin(cmd);
      m_clouds.record(cmd, s.sky.clouds, light.toLight, atmosphere::kObserverAltitudeKm, preview, set(), m_drift);
      m_cloudsTimer.end(cmd);
      m_cloudsBaked   = s.sky.clouds;
      m_cloudsSun     = light.toLight;
      m_cloudsDrift   = m_drift;
      m_cloudsPreview = preview;
      m_cloudsFull    = !preview;
      rebuilt         = true;
    }
  }

  // the field, of everything it is lit by
  const Made made{.light         = bakedOf(light),
                  .clouds        = s.sky.clouds,
                  .cloudsSettled = !m_cloudsPreview,
                  .tablesSettled = m_tables.quality() == wanted};
  if(!m_baked || !(*m_baked == made) || rebuilt) {
    recordBake(cmd, light, s.sky.clouds, made.cloudsSettled && made.tablesSettled);
    m_baked = made;
  }
  if(!m_written || !(*m_written == light))
    writeFrame(cmd, light);
  m_owes = !(m_tables.quality() == wanted) || m_cloudsPreview || drifting;
  return {.on = true, .lightChanged = changed};
}

Sky::BakedLight Sky::bakedOf(const scene::SkyLight& light) {
  return {.toLight     = light.toLight,
          .toSecond    = light.toSecond,
          .toMoon      = light.toMoon,
          .secondScale = light.secondScale,
          .nightScale  = light.nightScale};
}

void Sky::recordBake(VkCommandBuffer cmd, const scene::SkyLight& light, const scene::Clouds& clouds, bool settled) {
  // the frames in flight may still read the field, its sums and its disk
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_NONE, VK_ACCESS_2_NONE);
  m_bakeTimer.begin(cmd);
  const bool                    cloudy = clouds.any() && m_clouds.created() && m_clouds.baked();
  const ::shaderio::SkyBakePush push{
      .sunDirection     = light.toLight,
      .observerAltitude = atmosphere::kObserverAltitudeKm,
      .secondDirection  = light.toSecond,
      .secondScale      = light.secondScale,
      .moonDirection    = light.toMoon,
      .nightScale       = light.nightScale,
      .sunDisk          = m_sunDisk.address,
      .pyramid          = m_pyramidBuffer.address,
      .meter            = settled ? m_meter.address : 0,
      .cloudAir         = cloudy ? m_clouds.airAddress() : 0,
      .clouds           = cloudy ? 1 : 0,
      .cloudPreview     = cloudy && m_clouds.showingPreview() ? 1 : 0,
      .cloudTop         = cloudy ? cloudTopKm(clouds) : 0.0f,
  };
  // its first level, as storage: a view of every level can't be written
  const VkDescriptorImageInfo target{.imageView = m_lightingLevel, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkWriteDescriptorSet  write  = storageImage(0, &target);
  const VkDescriptorSet       sets[] = {set()};
  m_bake.dispatch(cmd, std::span(&write, 1), &push, {SKY_BAKE_WIDTH, SKY_BAKE_HEIGHT}, SKY_BAKE_GROUP, sets);
  sky::computeBarrier(cmd);
  m_pyramid.dispatch(cmd, std::span(&write, 1), &push, {1, 1}, 1, sets);
  sky::computeBarrier(cmd);
  m_pdf.dispatch(cmd, std::span(&write, 1), &push, {SKY_BAKE_WIDTH, SKY_BAKE_HEIGHT}, SKY_BAKE_GROUP, sets);
  sky::computeBarrier(cmd);
  sky::generateMips(cmd, m_lighting.image, {SKY_BAKE_WIDTH, SKY_BAKE_HEIGHT, 1}, m_lightingLevels);
  sky::computeBarrier(cmd);
  m_bakeTimer.end(cmd);
  m_meterRecorded = m_meterRecorded || settled;
}

void Sky::writeFrame(VkCommandBuffer cmd, const scene::SkyLight& light) {
  const ::shaderio::SkyFrame frame{
      .sunDisk          = m_sunDisk.address,
      .pyramid          = m_pyramidBuffer.address,
      .stars            = m_stars.address,
      .starCells        = m_starCells.address,
      .toLight          = glm::vec4(light.toLight, light.lightIsMoon ? 1.0f : 0.0f),
      .toMoon           = glm::vec4(light.toMoon, light.moonScale),
      .toSecond         = glm::vec4(light.toSecond, light.secondScale),
      .celestialX       = glm::vec4(light.celestial[0], light.nightScale),
      .celestialY       = glm::vec4(light.celestial[1], light.moonEarthshine),
      .celestialZ       = glm::vec4(light.celestial[2], light.sunScale),
      .cloudShadowShift = glm::vec2(0.0f),
      .observerAltitude = atmosphere::kObserverAltitudeKm,
      .pixelAngle       = 0.0f,
  };
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_NONE,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT);
  vkCmdUpdateBuffer(cmd, m_frame.buffer, 0, sizeof(frame), &frame);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  m_written = light;
}

std::optional<scene::CloudReading> Sky::takeReading(uint64_t completedFrame) {
  if(!m_meterDue || completedFrame < m_meterFrame || !m_meter.mapping)
    return std::nullopt;
  m_meterDue = false;
  vmaInvalidateAllocation(*m_alloc, m_meter.allocation, 0, VK_WHOLE_SIZE);
  const auto* meter = reinterpret_cast<const glm::vec2*>(m_meter.mapping);
  double      clear = 0.0, clouded = 0.0;
  for(uint32_t i = 0; i < kGridCells; ++i) {
    clear += meter[i].x;
    clouded += meter[i].y;
  }
  const scene::CloudReading reading{.sky = clear > 0.0 ? float(clouded / clear) : 1.0f,
                                    .sun = std::clamp(meter[kGridCells].x, 0.0f, 1.0f)};
  if(reading == m_reading)
    return std::nullopt;
  m_reading = reading;
  LOGI("Renderer: the sky's clouds leave %.0f%% of its light and %.0f%% of the sun's\n", 100.0 * reading.sky,
       100.0 * reading.sun);
  return reading;
}

void Sky::logTimes() {
  // each bake's GPU time once it is read back, for the log
  const auto said = [](GpuTimer& timer, uint32_t& timed, auto say) {
    if(timer.count() != timed) {
      timed = timer.count();
      say(timer.lastMs());
    }
  };
  said(m_tablesTimer, m_tablesTimed, [this](double ms) {
    LOGI("Renderer: the sky's tables built in %.1f ms on the GPU (%s: %d orders)\n", ms,
         m_tablesFinal ? "settled" : "a drag's", m_tables.quality().scatteringOrders);
  });
  said(m_cloudsTimer, m_cloudsTimed, [this](double ms) {
    LOGI("Renderer: the sky's clouds baked in %.1f ms on the GPU (%s)\n", ms, m_cloudsFull ? "full" : "a drag's preview");
  });
  said(m_bakeTimer, m_bakeTimed,
       [](double ms) { LOGI("Renderer: the sky's lighting field baked in %.1f ms on the GPU\n", ms); });
}

void Sky::releaseField() {
  const VkDevice dev = m_device->context().getDevice();
  m_alloc->destroyImage(m_lighting);
  for(nvvk::Buffer* buffer : {&m_pyramidBuffer, &m_sunDisk, &m_meter, &m_frame, &m_stars, &m_starCells})
    m_alloc->destroyBuffer(*buffer);
  if(m_lightingLevel)
    vkDestroyImageView(dev, m_lightingLevel, nullptr);
  if(m_roundSampler)
    vkDestroySampler(dev, m_roundSampler, nullptr);
  m_lightingLevel = VK_NULL_HANDLE;
  m_roundSampler  = VK_NULL_HANDLE;
}

void Sky::deinit() {
  if(!m_device)
    return;
  const VkDevice dev = m_device->context().getDevice();
  m_tables.deinit();
  m_clouds.deinit();
  m_bake.deinit();
  m_pyramid.deinit();
  m_pdf.deinit();
  for(GpuTimer* timer : {&m_tablesTimer, &m_cloudsTimer, &m_bakeTimer})
    timer->deinit();
  for(nvvk::Image* image : {&m_flat, &m_volume, &m_unshaded, &m_lighting})
    m_alloc->destroyImage(*image);
  for(nvvk::Buffer* buffer : {&m_noAtmosphere, &m_pyramidBuffer, &m_sunDisk, &m_meter, &m_frame, &m_stars, &m_starCells})
    m_alloc->destroyBuffer(*buffer);
  for(VkSampler sampler : {m_sampler, m_roundSampler})
    if(sampler)
      vkDestroySampler(dev, sampler, nullptr);
  if(m_lightingLevel)
    vkDestroyImageView(dev, m_lightingLevel, nullptr);
  m_roundSampler  = VK_NULL_HANDLE;
  m_lightingLevel = VK_NULL_HANDLE;
  if(m_pool)
    vkDestroyDescriptorPool(dev, m_pool, nullptr);  // and its sets
  if(m_setLayout)
    vkDestroyDescriptorSetLayout(dev, m_setLayout, nullptr);
  m_sampler   = VK_NULL_HANDLE;
  m_pool      = VK_NULL_HANDLE;
  m_setLayout = VK_NULL_HANDLE;
  m_sets      = {};
  m_setsMade  = 0;
  m_set       = 0;
  m_made      = false;
  m_baked.reset();
  m_cloudsBaked.reset();
  m_written.reset();
  m_last.reset();
  m_device = nullptr;
  m_alloc  = nullptr;
}

}  // namespace fv::render
