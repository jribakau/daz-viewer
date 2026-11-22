#include "engine/render/sky_clouds.hpp"

#include "engine/render/images.hpp"
#include "engine/render/sky_images.hpp"

#include "sky_clouds_bake.slang.h"   // the passes' SPIR-V, compiled from Slang at build time
#include "sky_clouds_noise.slang.h"  //

#include <nvvk/barriers.hpp>
#include <nvvk/mipmaps.hpp>

#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <cmath>
#include <format>
#include <vector>

// The cloud model's arithmetic as the shaders have it, for the parameter block (it includes nothing and
// declares no namespace: shaderio's, where its types and lerp are)
namespace shaderio {
#include "engine/render/shaders/sky/sky_clouds.h.slang"
}  // namespace shaderio

namespace fv::render {

namespace {
using B = ::shaderio::SkyCloudsBakeBindings;
using N = ::shaderio::SkyCloudsNoiseBindings;

constexpr VkFormat kCloudFormat  = VK_FORMAT_R16G16B16A16_SFLOAT;  // light and transmittance, linear
constexpr VkFormat kShadowFormat = VK_FORMAT_R16_SFLOAT;           // the sun's transmittance
constexpr VkFormat kNoiseFormat  = VK_FORMAT_R8_UNORM;
constexpr VkFormat kMapFormat    = VK_FORMAT_R8G8B8A8_UNORM;
// the image with no clouds: nothing of their light, the sky let through whole
constexpr VkClearColorValue kNoClouds{.float32 = {0.0f, 0.0f, 0.0f, 1.0f}};
// the shadows with no clouds: the sun everywhere
constexpr VkClearColorValue kNoShadow{.float32 = {1.0f, 0.0f, 0.0f, 0.0f}};
// the 3D noise's workgroup a side (sky_clouds_noise.slang's numthreads)
constexpr uint32_t kVolumeGroup = 4;
// a full turn, radians: a column of the image spans this over its width
constexpr float kFullTurn = 6.2831853f;
// the golden ratio's and the silver ratio's fractions, so successive seeds land far apart and never on a
// multiple of the noise's periods; within this many km, where a float still resolves the detail noise
constexpr double kGolden      = 0.6180339887498949;
constexpr double kSilver      = 0.4142135623730950;
constexpr double kSeedReachKm = 5000.0;
// the march's frame for a level land: no turn
constexpr glm::vec4 kNoTurn{0.0f, 0.0f, 0.0f, 1.0f};
static_assert(sizeof(::shaderio::SkyCloudsParameters) % 4 == 0 && sizeof(::shaderio::SkyCloudsParameters) <= 65536,
              "vkCmdUpdateBuffer's limits");
static_assert(sizeof(::shaderio::SkyCloudsPushConstant) <= 128, "every device takes 128 bytes of push constants");
// the bake's entry points, in Pass's order, and the noise's, in Noise's
constexpr const char* kPassEntries[]  = {"main", "filterMain", "airMain", "airShadeMain", "shadowMain", "shaftsMain"};
constexpr const char* kNoiseEntries[] = {"shapeMain", "detailMain", "weatherMain", "turbulenceMain"};
}  // namespace

glm::vec2 cloudSeedOffsetKm(uint32_t seed) {
  const double a = std::fmod(double(seed) * kGolden, 1.0);
  const double b = std::fmod(double(seed) * kSilver, 1.0);
  return {float(a * kSeedReachKm), float(b * kSeedReachKm)};
}

int cloudType(scene::Clouds::Kind kind) {
  switch(kind) {
    case scene::Clouds::Kind::Stratocumulus:
      return ::shaderio::CLOUD_TYPE_STRATOCUMULUS;
    case scene::Clouds::Kind::Stratus:
      return ::shaderio::CLOUD_TYPE_STRATUS;
    case scene::Clouds::Kind::Cumulus:
      break;
  }
  return ::shaderio::CLOUD_TYPE_CUMULUS;
}

::shaderio::SkyCloudsParameters cloudBakeParameters(const scene::Clouds& clouds, bool preview) {
  ::shaderio::SkyCloudsParameters p = ::shaderio::cloudWithQuality(
      ::shaderio::cloudSkyParameters(clouds.coverage, clouds.thicknessKm, cloudType(clouds.kind), clouds.mid, clouds.high), preview);
  // the arrangement moves the weather map under the observer, and the billows within it
  const glm::vec2 offset = cloudSeedOffsetKm(clouds.seed);
  p.weatherOffset        = offset;
  p.shapeOffset          = glm::fract(glm::vec3(offset.x, 0.0f, offset.y) / ::shaderio::CLOUD_SHAPE_PERIOD);
  return p;
}

float cloudSunlitGround(const scene::Clouds& clouds) {
  return ::shaderio::cloudSunlitAirOfTiers(clouds.coverage, clouds.mid, clouds.high);
}

float cloudTopKm(const scene::Clouds& clouds) {
  return clouds.any() ? cloudBakeParameters(clouds, false).maxHeight : 0.0f;
}

std::string SkyClouds::init(VkDevice device, nvvk::ResourceAllocator& alloc, VkDescriptorSetLayout skyLayout) {
  m_device = device;
  m_alloc  = &alloc;
  std::vector<VkDescriptorSetLayoutBinding> bake;
  for(uint32_t b : {uint32_t(B::eCloudBakeOut), uint32_t(B::eCloudBakeFiltered), uint32_t(B::eCloudBakeDepthRaw),
                    uint32_t(B::eCloudBakeDepth), uint32_t(B::eCloudBakeShadow), uint32_t(B::eCloudBakeShafts)})
    bake.push_back({.binding = b, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1});
  for(uint32_t b : {uint32_t(B::eCloudBakeShape), uint32_t(B::eCloudBakeDetail), uint32_t(B::eCloudBakeWeather),
                    uint32_t(B::eCloudBakeTurbulence)})
    bake.push_back({.binding = b, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1});
  bake.push_back({.binding = B::eCloudBakeParams, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .descriptorCount = 1});
  bake.push_back({.binding = B::eCloudBakeAir, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1});
  for(uint32_t pass = 0; pass < PassCount; ++pass)
    if(std::string error = m_passes[pass].init(device, std::format("clouds' {}", kPassEntries[pass]), bake,
                                               sizeof(::shaderio::SkyCloudsPushConstant), sky_clouds_bake_slang,
                                               std::span(&skyLayout, 1), kPassEntries[pass]);
       !error.empty())
      return error;
  std::vector<VkDescriptorSetLayoutBinding> noise;
  for(uint32_t b : {uint32_t(N::eCloudNoiseShape), uint32_t(N::eCloudNoiseDetail), uint32_t(N::eCloudNoiseWeather),
                    uint32_t(N::eCloudNoiseTurbulence)})
    noise.push_back({.binding = b, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1});
  for(uint32_t pass = 0; pass < NoiseCount; ++pass)
    if(std::string error = m_noise[pass].init(device, std::format("clouds' {}", kNoiseEntries[pass]), noise, 0,
                                              sky_clouds_noise_slang, {}, kNoiseEntries[pass]);
       !error.empty())
      return error;
  for(auto [sampler, u, v] :
      {std::tuple(&m_repeat, true, true), std::tuple(&m_round, true, false), std::tuple(&m_clamp, false, false)})
    if(const VkResult r = sky::makeSampler(device, u, v, *sampler); r != VK_SUCCESS)
      return std::format("The clouds' samplers could not be made ({}).", string_VkResult(r));
  return {};
}

std::string SkyClouds::create(VkCommandBuffer cmd) {
  if(m_created)
    return {};
  using sky::makeImage;
  m_imageLevels             = nvvk::mipLevels(kCloudImageSize);
  const uint32_t shapeMips  = nvvk::mipLevels(uint32_t(CLOUD_SHAPE_NOISE_SIZE));
  const uint32_t detailMips = nvvk::mipLevels(uint32_t(CLOUD_DETAIL_NOISE_SIZE));
  const uint32_t mapMips    = nvvk::mipLevels(VkExtent2D{CLOUD_WEATHER_SIZE, CLOUD_WEATHER_SIZE});
  struct Made {
    nvvk::Image* image;
    VkExtent3D   extent;
    VkFormat     format;
    uint32_t     levels;
    VkSampler    sampler;
  };
  const Made made[] = {
      {&m_shapeNoise, {CLOUD_SHAPE_NOISE_SIZE, CLOUD_SHAPE_NOISE_SIZE, CLOUD_SHAPE_NOISE_SIZE}, kNoiseFormat, shapeMips, m_repeat},
      {&m_detailNoise, {CLOUD_DETAIL_NOISE_SIZE, CLOUD_DETAIL_NOISE_SIZE, CLOUD_DETAIL_NOISE_SIZE}, kNoiseFormat, detailMips, m_repeat},
      {&m_weatherNoise, {CLOUD_WEATHER_SIZE, CLOUD_WEATHER_SIZE, 1}, kMapFormat, mapMips, m_repeat},
      {&m_turbulenceNoise, {CLOUD_TURBULENCE_SIZE, CLOUD_TURBULENCE_SIZE, 1}, kMapFormat, 1, m_repeat},
      {&m_image, {kCloudImageSize.width, kCloudImageSize.height, 1}, kCloudFormat, m_imageLevels, m_round},
      {&m_preview, {kCloudPreviewSize.width, kCloudPreviewSize.height, 1}, kCloudFormat, 1, m_round},
      {&m_raw, {kCloudImageSize.width, kCloudImageSize.height, 1}, kCloudFormat, 1, m_round},
      {&m_shadow, {CLOUD_SHADOW_SIZE, CLOUD_SHADOW_SIZE, 1}, kShadowFormat, 1, m_clamp},
      {&m_shafts, {CLOUD_SHAFTS_SIZE, CLOUD_SHAFTS_SIZE, 1}, kShadowFormat, 1, m_clamp},
      {&m_noDepth, {1, 1, 1}, kShadowFormat, 1, m_clamp},
  };
  // what was made before one failed goes with it: a later try makes them all again (nothing is recorded
  // into `cmd` until all is made)
  const auto failed = [this](std::string error) {
    release();
    return error;
  };
  for(const Made& m : made) {
    if(const VkResult r = makeImage(*m_alloc, *m.image, m.extent, m.format, m.levels); r != VK_SUCCESS)
      return failed(std::format("the clouds don't fit in GPU memory ({})", string_VkResult(r)));
    m.image->descriptor.sampler = m.sampler;
  }
  for(auto [image, format, volume, view] : {std::tuple(&m_shapeNoise, kNoiseFormat, true, &m_shapeLevel),
                                            std::tuple(&m_detailNoise, kNoiseFormat, true, &m_detailLevel),
                                            std::tuple(&m_weatherNoise, kMapFormat, false, &m_weatherLevel),
                                            std::tuple(&m_image, kCloudFormat, false, &m_imageLevel)})
    if(const VkResult r = sky::makeLevelView(m_device, *image, format, volume, *view); r != VK_SUCCESS)
      return failed(std::format("the clouds' views could not be made ({})", string_VkResult(r)));
  if(VkResult r = m_alloc->createBuffer(m_parameters, sizeof(::shaderio::SkyCloudsParameters),
                                        VK_BUFFER_USAGE_2_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT);
     r != VK_SUCCESS
     || (r = m_alloc->createBuffer(m_air, 2 * sizeof(float), VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT))
            != VK_SUCCESS)
    return failed(std::format("the clouds' parameters couldn't be put on the GPU ({})", string_VkResult(r)));

  // GENERAL for life, then the noise, written once, with its levels: takram reads the weather map, and
  // the march the volumes, at a level by distance
  for(const Made& m : made)
    nvvk::cmdImageMemoryBarrier(cmd, {m.image->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL});
  const auto storage = [](VkImageView view) {
    return VkDescriptorImageInfo{.imageView = view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  };
  const VkDescriptorImageInfo targets[] = {storage(m_shapeLevel), storage(m_detailLevel), storage(m_weatherLevel),
                                           storage(m_turbulenceNoise.descriptor.imageView)};
  const VkWriteDescriptorSet  writes[]  = {storageImage(N::eCloudNoiseShape, &targets[0]),
                                           storageImage(N::eCloudNoiseDetail, &targets[1]),
                                           storageImage(N::eCloudNoiseWeather, &targets[2]),
                                           storageImage(N::eCloudNoiseTurbulence, &targets[3])};
  m_noise[Shape].dispatch(cmd, writes, nullptr, {CLOUD_SHAPE_NOISE_SIZE, CLOUD_SHAPE_NOISE_SIZE}, kVolumeGroup, {},
                          sky::groupsOf(CLOUD_SHAPE_NOISE_SIZE, kVolumeGroup));
  m_noise[Detail].dispatch(cmd, writes, nullptr, {CLOUD_DETAIL_NOISE_SIZE, CLOUD_DETAIL_NOISE_SIZE}, kVolumeGroup, {},
                           sky::groupsOf(CLOUD_DETAIL_NOISE_SIZE, kVolumeGroup));
  m_noise[Weather].dispatch(cmd, writes, nullptr, {CLOUD_WEATHER_SIZE, CLOUD_WEATHER_SIZE}, CLOUD_WORKGROUP_SIZE);
  m_noise[Turbulence].dispatch(cmd, writes, nullptr, {CLOUD_TURBULENCE_SIZE, CLOUD_TURBULENCE_SIZE}, CLOUD_WORKGROUP_SIZE);
  sky::computeBarrier(cmd);
  sky::generateMips(cmd, m_weatherNoise.image, {CLOUD_WEATHER_SIZE, CLOUD_WEATHER_SIZE, 1}, mapMips);
  sky::generateMips(cmd, m_shapeNoise.image, {CLOUD_SHAPE_NOISE_SIZE, CLOUD_SHAPE_NOISE_SIZE, CLOUD_SHAPE_NOISE_SIZE}, shapeMips);
  sky::generateMips(cmd, m_detailNoise.image, {CLOUD_DETAIL_NOISE_SIZE, CLOUD_DETAIL_NOISE_SIZE, CLOUD_DETAIL_NOISE_SIZE}, detailMips);
  // and the images clear: a sky with no clouds is the sky before any bake
  for(const nvvk::Image* image : {&m_image, &m_preview, &m_raw})
    sky::clearImage(cmd, image->image, kNoClouds);
  for(const nvvk::Image* image : {&m_shadow, &m_shafts, &m_noDepth})
    sky::clearImage(cmd, image->image, kNoShadow);
  sky::computeBarrier(cmd);
  m_created = true;
  m_clear   = true;
  return {};
}

void SkyClouds::record(VkCommandBuffer      cmd,
                       const scene::Clouds& clouds,
                       const glm::vec3&     sunDirection,
                       float                observerKm,
                       bool                 preview,
                       VkDescriptorSet      skySet,
                       const glm::vec2&     driftKm) {
  if(!m_created || (!clouds.any() && m_clear))
    return;  // nothing to bake, and the images say so already
  // the frames in flight may still read the last bake and its parameters
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_NONE,
                         VK_ACCESS_2_NONE);
  if(!clouds.any()) {
    for(const nvvk::Image* image : {&m_image, &m_preview})
      sky::clearImage(cmd, image->image, kNoClouds);
    for(const nvvk::Image* image : {&m_shadow, &m_shafts})
      sky::clearImage(cmd, image->image, kNoShadow);
    sky::computeBarrier(cmd);
    m_clear          = true;
    m_showingPreview = false;
    m_baked          = false;
    return;
  }
  const ::shaderio::SkyCloudsParameters params = cloudBakeParameters(clouds, preview);
  vkCmdUpdateBuffer(cmd, m_parameters.buffer, 0, sizeof(params), &params);
  nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                         VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
  const VkExtent2D                        size = preview ? kCloudPreviewSize : kCloudImageSize;
  const ::shaderio::SkyCloudsPushConstant push{
      .imageSize        = {size.width, size.height},
      .observerAltitude = observerKm,
      .sunlitAir        = cloudSunlitGround(clouds),
      .sunDirection     = sunDirection,
      .texelAngle       = kFullTurn / float(size.width),
      .land             = -driftKm,  // the scene's origin under the clouds as they have drifted
      .firstRow         = 0,
      .writeDepth       = 0,
      .whole            = 0,
      .shaftsAltitude   = observerKm,
      .shaftsLand       = -driftKm,
      .frame            = kNoTurn,
  };
  const auto image = [](VkImageView view) {
    return VkDescriptorImageInfo{.imageView = view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  };
  const VkDescriptorImageInfo  out      = image(preview ? m_preview.descriptor.imageView : m_raw.descriptor.imageView);
  const VkDescriptorImageInfo  filtered = image(m_imageLevel);
  const VkDescriptorImageInfo  noDepth  = image(m_noDepth.descriptor.imageView);
  const VkDescriptorImageInfo  shadow   = image(m_shadow.descriptor.imageView);
  const VkDescriptorImageInfo  shafts   = image(m_shafts.descriptor.imageView);
  const VkDescriptorBufferInfo uniform{.buffer = m_parameters.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
  const VkDescriptorBufferInfo air{.buffer = m_air.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
  const VkWriteDescriptorSet   writes[] = {
      storageImage(B::eCloudBakeOut, &out),
      storageImage(B::eCloudBakeFiltered, &filtered),
      storageImage(B::eCloudBakeDepthRaw, &noDepth),
      storageImage(B::eCloudBakeDepth, &noDepth),
      storageImage(B::eCloudBakeShadow, &shadow),
      storageImage(B::eCloudBakeShafts, &shafts),
      sampledImage(B::eCloudBakeShape, &m_shapeNoise.descriptor),
      sampledImage(B::eCloudBakeDetail, &m_detailNoise.descriptor),
      sampledImage(B::eCloudBakeWeather, &m_weatherNoise.descriptor),
      sampledImage(B::eCloudBakeTurbulence, &m_turbulenceNoise.descriptor),
      {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
       .dstBinding      = B::eCloudBakeParams,
       .descriptorCount = 1,
       .descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
       .pBufferInfo     = &uniform},
      {.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
       .dstBinding      = B::eCloudBakeAir,
       .descriptorCount = 1,
       .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
       .pBufferInfo     = &air},
  };
  const std::span<const VkDescriptorSet> sets(&skySet, 1);
  // first what the clouds leave of the sun's and the sky's light on the air, which the march reads; and
  // their shadow on the land round the scene and over the wider square, a drag's preview's too: the light
  // on the scene follows the clouds as they are dragged
  m_passes[Air].dispatch(cmd, writes, &push, {1, 1}, 1, sets);
  m_passes[Shadow].dispatch(cmd, writes, &push, {CLOUD_SHADOW_SIZE, CLOUD_SHADOW_SIZE}, CLOUD_WORKGROUP_SIZE, sets);
  m_passes[Shafts].dispatch(cmd, writes, &push, {CLOUD_SHAFTS_SIZE, CLOUD_SHAFTS_SIZE}, CLOUD_WORKGROUP_SIZE, sets);
  sky::computeBarrier(cmd);
  m_passes[March].dispatch(cmd, writes, &push, size, CLOUD_WORKGROUP_SIZE, sets);
  sky::computeBarrier(cmd);
  m_passes[AirShade].dispatch(cmd, writes, &push, size, CLOUD_WORKGROUP_SIZE, sets);
  if(!preview) {
    // the raw march through the filter into the cloud image: its neighbours' marches average out the
    // noise of eight a texel; the lighting field's bake reads it two levels down
    sky::computeBarrier(cmd);
    m_passes[Filter].dispatch(cmd, writes, &push, size, CLOUD_WORKGROUP_SIZE, sets);
    sky::computeBarrier(cmd);
    sky::generateMips(cmd, m_image.image, {kCloudImageSize.width, kCloudImageSize.height, 1}, m_imageLevels);
  }
  sky::computeBarrier(cmd);
  m_clear          = false;
  m_showingPreview = preview;
  m_baked          = true;
}

void SkyClouds::release() {
  for(VkImageView view : {m_shapeLevel, m_detailLevel, m_weatherLevel, m_imageLevel})
    if(view)
      vkDestroyImageView(m_device, view, nullptr);
  m_shapeLevel = m_detailLevel = m_weatherLevel = m_imageLevel = VK_NULL_HANDLE;
  for(nvvk::Image* image : {&m_shapeNoise, &m_detailNoise, &m_weatherNoise, &m_turbulenceNoise, &m_image, &m_preview,
                            &m_raw, &m_shadow, &m_shafts, &m_noDepth})
    m_alloc->destroyImage(*image);
  m_alloc->destroyBuffer(m_parameters);
  m_alloc->destroyBuffer(m_air);
  m_created = false;
}

void SkyClouds::deinit() {
  for(ComputePipeline& pass : m_passes)
    pass.deinit();
  for(ComputePipeline& pass : m_noise)
    pass.deinit();
  if(m_device && m_alloc)
    release();
  if(m_device)
    for(VkSampler sampler : {m_repeat, m_round, m_clamp})
      if(sampler)
        vkDestroySampler(m_device, sampler, nullptr);
  m_repeat = m_round = m_clamp = VK_NULL_HANDLE;
  m_created                    = false;
  m_alloc                      = nullptr;
  m_device                     = VK_NULL_HANDLE;
}

}  // namespace fv::render
