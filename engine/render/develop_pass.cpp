#include "engine/render/develop_pass.hpp"

#include "engine/render/device.hpp"
#include "engine/render/images.hpp"
#include "engine/render/shaders/bloom.h"
#include "engine/render/shaders/shader_io.h"

#include "develop.slang.h"  // the pass's SPIR-V, compiled from Slang at build time

#include <nvvk/barriers.hpp>
#include <volk.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <iterator>
#include <utility>

namespace fv::render {

namespace {
constexpr uint32_t kGroupSize = 16;  // develop.slang's numthreads, in x and y

constexpr uint32_t kLightBinding    = 0;
constexpr uint32_t kPictureBinding  = 1;
constexpr uint32_t kDenoisedBinding = 2;
constexpr uint32_t kGlowBinding     = 3;
constexpr uint32_t kStarBinding     = 4;
constexpr uint32_t kHdrBinding      = 5;
constexpr uint32_t kMomentsBinding  = 6;
// The moments' format (the still denoiser's), which the binding where there are none holds a texel of
constexpr VkFormat kMomentsFormat = VK_FORMAT_R32_SFLOAT;

static_assert(sizeof(shaderio::DevelopPush) == 152);
static_assert(offsetof(shaderio::DevelopPush, regions) == 128);

// `value` held within 0 and `most`; 0 for what isn't a number
float within(float value, float most) {
  return value > 0.0f ? std::min(value, most) : 0.0f;  // NaN too
}

// The white balance, nvpro_core2's getColorCorrectionMatrix (tonemap_functions.h.slang) in plain glm:
// a light is taken into CMCCAT2000 (Süsstrunk, Holm and Finlayson 2001: the best of the sensors they
// tried at keeping colours under another light), scaled by the neutral white point's colour over the
// white balance's there, and taken back. Unlike nvpro_core2's, the neutral is the fit's own 6500 K
// with no tint, not sRGB's white: D65 lies off the Planckian locus, so its 6500 K left the picture
// about 2% green. Matrices here are as written, a row at a time.

// A 3x3 matrix from its rows
glm::mat3 rows(glm::vec3 a, glm::vec3 b, glm::vec3 c) {
  return glm::transpose(glm::mat3(a, b, c));
}

// CIE 1931 XYZ to CMCCAT2000, linear sRGB (BT.709) to CMCCAT2000, and back
const glm::mat3 kCmccatFromXyz = rows({0.7982f, 0.3389f, -0.1371f}, {-0.5918f, 1.5512f, 0.0406f}, {0.0008f, 0.0239f, 0.9753f});
const glm::mat3 kCmccatFromRgb =
    rows({0.39858179f, 0.51147528f, 0.03823013f}, {0.08651038f, 0.90263008f, 0.04376704f}, {0.02423435f, 0.13363512f, 0.92889263f});
const glm::mat3 kRgbFromCmccat = rows({2.86209568f, -1.61563711f, -0.04166966f},
                                      {-0.27259146f, 1.26953249f, -0.04859816f},
                                      {-0.0354543f, -0.14049009f, 1.0846294f});
// The CIE 1960 (u, v) of a black body at `kelvin`, `duv` across the Planckian locus: Krystek's fit
// (1985), as nvpro_core2's cie1960LightColor has it, with its slope taken analytically to step across
float evaluate(float t, float a, float b, float c) {
  return (a * t + b) * t + c;
}
glm::vec2 blackBodyUv(float t, float duv) {
  const float     rcpU  = 1.0f / evaluate(t, 7.08145163e-7f, 8.42420235e-4f, 1.0f);
  const float     rcpV  = 1.0f / evaluate(t, 1.61456053e-7f, -2.89741816e-5f, 1.0f);
  const glm::vec2 uv    = {evaluate(t, 1.28641212e-7f, 1.54118254e-4f, 0.860117757f) * rcpU,
                           evaluate(t, 4.20481691e-8f, 4.22806245e-5f, 0.317398726f) * rcpV};
  const glm::vec2 slope = glm::normalize(
      glm::vec2(evaluate(t, -7.68136056380576e-13f, -9.60894034459919e-7f, -0.000570462348979613f) * rcpU * rcpU,
                evaluate(t, -8.04477403759601e-12f, -1.8395552854377e-8f, 5.14769928267326e-5f) * rcpV * rcpV));
  return uv + duv * glm::vec2(slope.y, -slope.x);
}

// CIE 1960 (u, v) to CIE 1931 XYZ at a brightness Y of 1; xy pulled in where z would go below 0, as
// a low temperature far off the locus would have it
glm::vec3 xyzOfUv(glm::vec2 uv) {
  glm::vec2 xy = uv * glm::vec2(3.0f, 2.0f) / (2.0f * uv.x - 8.0f * uv.y + 4.0f);
  xy /= std::max(1.0f, xy.x + xy.y);
  return {xy.x / xy.y, 1.0f, (1.0f - xy.x) / xy.y - 1.0f};
}

// A look's tone map as the shader reads it (DevelopPush::toneMap)
uint32_t toneMapOf(scene::Look::ToneMap toneMap) {
  switch(toneMap) {
    case scene::Look::ToneMap::Aces:
      return shaderio::kToneMapAces;
    case scene::Look::ToneMap::Neutral:
      break;
  }
  return shaderio::kToneMapNeutral;
}
}  // namespace

std::string DevelopPass::init(Device& device) {
  m_device           = &device;
  const VkDevice dev = device.context().getDevice();
  // clamped to the edge: a tap past it would bring in light from the frame's far side
  const VkSamplerCreateInfo samplerInfo{.sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                                        .magFilter    = VK_FILTER_LINEAR,
                                        .minFilter    = VK_FILTER_LINEAR,
                                        .mipmapMode   = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                                        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
  if(const VkResult r = vkCreateSampler(dev, &samplerInfo, nullptr, &m_sampler); r != VK_SUCCESS)
    return std::format("The develop pass's sampler could not be made ({}).", string_VkResult(r));

  const VkDescriptorSetLayoutBinding bindings[] = {
      {.binding = kLightBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
      {.binding = kPictureBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
      {.binding = kDenoisedBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
      {.binding = kGlowBinding, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1},
      {.binding = kStarBinding, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1},
      {.binding = kHdrBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
      {.binding = kMomentsBinding, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1},
  };
  if(const VkResult r = makeImage(device.allocator(), m_noMoments, kMomentsFormat, VK_IMAGE_USAGE_STORAGE_BIT, {1, 1}); r != VK_SUCCESS)
    return std::format("The develop pass's images could not be made ({}).", string_VkResult(r));
  m_noMomentsReady = false;
  if(std::string error = m_pipeline.init(dev, "develop pass", bindings, sizeof(shaderio::DevelopPush), develop_slang);
     !error.empty())
    return error;
  if(std::string error = m_bloom.init(device, m_sampler); !error.empty())
    return error;
  if(std::string error = m_localExposure.init(device); !error.empty())
    return error;
  for(GpuTimer* timer : {&m_timer, &m_bloomTimer, &m_localExposureTimer})
    if(std::string error = timer->init(device); !error.empty())
      return error;
  return {};
}

void DevelopPass::deinit() {
  if(!m_device)
    return;
  m_pipeline.deinit();
  m_bloom.deinit();
  m_localExposure.deinit();
  for(GpuTimer* timer : {&m_timer, &m_bloomTimer, &m_localExposureTimer})
    timer->deinit();
  m_device->allocator().destroyImage(m_noMoments);
  vkDestroySampler(m_device->context().getDevice(), m_sampler, nullptr);
  m_sampler = VK_NULL_HANDLE;
  m_device  = nullptr;
}

void DevelopPass::resetTimes() {
  for(GpuTimer* timer : {&m_timer, &m_bloomTimer, &m_localExposureTimer})
    timer->resetTotal();
}

std::string DevelopPass::times() const {
  const auto  mean = [](const GpuTimer& t) { return t.count() > 0 ? t.totalMs() / t.count() : 0.0; };
  std::string out  = std::format("{:.2f} ms a frame", mean(m_timer));
  if(m_bloomTimer.count() > 0)
    out += std::format(", bloom {:.2f} ms", mean(m_bloomTimer));
  if(m_localExposureTimer.count() > 0)
    out += std::format(", local exposure {:.2f} ms", mean(m_localExposureTimer));
  return out;
}

std::array<glm::vec3, 3> developInputRows(const scene::Look& look) {
  const float kelvin = std::clamp(look.whiteBalanceK, scene::Look::kMinWhiteBalanceK, scene::Look::kMaxWhiteBalanceK);
  const float tint   = std::clamp(look.tint, -scene::Look::kMaxTint, scene::Look::kMaxTint);
  const glm::vec3 whitePoint = kCmccatFromXyz * xyzOfUv(blackBodyUv(kelvin, tint));
  const glm::vec3 neutral    = kCmccatFromXyz * xyzOfUv(blackBodyUv(scene::Look::kNeutralWhiteBalanceK, 0.0f));
  const glm::vec3 scale      = look.toneMapExposure() * neutral / whitePoint;
  // each CMCCAT2000 channel scaled (a diagonal matrix's rows), between the two conversions
  const glm::mat3 matrix = glm::transpose(
      kRgbFromCmccat
      * glm::mat3(glm::vec3(scale.x, 0.0f, 0.0f), glm::vec3(0.0f, scale.y, 0.0f), glm::vec3(0.0f, 0.0f, scale.z)) * kCmccatFromRgb);
  return {matrix[0], matrix[1], matrix[2]};  // the transpose's columns: the matrix's rows
}

void DevelopPass::record(VkCommandBuffer cmd, const Inputs& in) {
  for(GpuTimer* timer : {&m_timer, &m_bloomTimer, &m_localExposureTimer})
    timer->poll();
  using scene::Look;
  const Look& look     = in.look;
  const float exposure = look.toneMapExposure() > 0.0f ? look.toneMapExposure() : 1.0f;
  // the look's bloom and local exposure where it has them, and they can be drawn at this size; display
  // values take neither
  const bool  flat  = in.view == shaderio::kDevelopFlat;
  float       bloom = flat ? 0.0f : within(look.bloom, Look::kMostBloom);
  const float star  = shaderio::bloomStarLines(in.blades) > 0 ? within(look.bloomStar, 1.0f) : 0.0f;
  float       lift  = flat ? 0.0f : within(look.liftShadows, 1.0f);
  float       hold  = flat ? 0.0f : within(look.holdHighlights, 1.0f);
  // the binding where there are no moments, made GENERAL once
  if(!std::exchange(m_noMomentsReady, true))
    nvvk::cmdImageMemoryBarrier(cmd, {.image         = m_noMoments.image,
                                      .oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED,
                                      .newLayout     = VK_IMAGE_LAYOUT_GENERAL,
                                      .srcStageMask  = VK_PIPELINE_STAGE_2_NONE,
                                      .dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                      .srcAccessMask = VK_ACCESS_2_NONE,
                                      .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT});
  const bool samplesMap = in.view == shaderio::kDevelopSamples && in.moments && in.guideSamples > 0;
  if(bloom > 0.0f && !m_bloom.ensure(cmd, in.extent))
    bloom = 0.0f;
  if((lift > 0.0f || hold > 0.0f) && !m_localExposure.ensure(in.extent))
    lift = hold = 0.0f;
  const bool locally = lift > 0.0f || hold > 0.0f;

  // the light as the stages before the picture sample it, and what they leave for it; any image they
  // don't draw stands in for theirs, unread
  const VkDescriptorImageInfo still{.sampler = m_sampler, .imageView = in.light, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkDescriptorImageInfo denoised{.sampler = m_sampler, .imageView = in.denoised, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  VkDescriptorImageInfo glow = still, starImage = still;
  if(bloom > 0.0f || locally)
    // the light's writes, the path tracer's or the network's, seen by them; and the last frame's reads
    // of what they write done
    nvvk::cmdMemoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                           VK_ACCESS_2_SHADER_WRITE_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
  if(bloom > 0.0f) {
    m_bloomTimer.begin(cmd);
    m_bloom.record(cmd, {.still         = still,
                         .denoised      = denoised,
                         .lightShare    = in.lightShare,
                         .extent        = in.extent,
                         .exposure      = exposure,
                         .star          = star > 0.0f,
                         .blades        = in.blades,
                         .bladeRotation = in.bladeRotation});
    m_bloomTimer.end(cmd);
    glow      = m_bloom.glow();
    starImage = star > 0.0f ? m_bloom.star() : glow;
  }
  if(locally) {
    m_localExposureTimer.begin(cmd);
    m_localExposure.record(cmd, {.still      = still,
                                 .denoised   = denoised,
                                 .glow       = glow,
                                 .star       = starImage,
                                 .lightShare = in.lightShare,
                                 .extent     = in.extent,
                                 .exposure   = exposure,
                                 .bloom      = bloom,
                                 .bloomStar  = star});
    m_localExposureTimer.end(cmd);
  }

  const VkDescriptorImageInfo lightInfo{.imageView = in.light, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkDescriptorImageInfo pictureInfo{.imageView = in.picture, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkDescriptorImageInfo denoisedInfo{.imageView = in.denoised, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  // without an HDR display, the picture (of the same format) stands in for its image, unwritten
  const bool                  hdr = in.hdr != VK_NULL_HANDLE && in.hdrPeak > 0.0f;
  const VkDescriptorImageInfo hdrInfo{.imageView = hdr ? in.hdr : in.picture, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkDescriptorImageInfo momentsInfo{.imageView   = samplesMap ? in.moments : m_noMoments.descriptor.imageView,
                                          .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
  const VkWriteDescriptorSet  writes[] = {
      storageImage(kLightBinding, &lightInfo),       storageImage(kPictureBinding, &pictureInfo),
      storageImage(kDenoisedBinding, &denoisedInfo), sampledImage(kGlowBinding, &glow),
      sampledImage(kStarBinding, &starImage),        storageImage(kHdrBinding, &hdrInfo),
      storageImage(kMomentsBinding, &momentsInfo),
  };
  const std::array<glm::vec3, 3> rows = developInputRows(look);
  const shaderio::DevelopPush    push{
      .frameRect      = in.frameRect,
      .inputRows      = {glm::vec4(rows[0], 0.0f), glm::vec4(rows[1], 0.0f), glm::vec4(rows[2], 0.0f)},
      .size           = glm::uvec2(in.extent.width, in.extent.height),
      .toneMap        = toneMapOf(look.toneMap),
      .lightShare     = in.lightShare,
      .contrast       = look.contrast,
      .saturation     = look.saturation,
      .vibrance       = look.vibrance,
      .vignette       = look.vignette,
      .exposure       = exposure,
      .bloom          = bloom,
      .bloomStar      = star,
      .liftShadows    = lift,
      .holdHighlights = hold,
      .view           = in.view,
      .hdrPeak        = hdr ? in.hdrPeak : 0.0f,
      .samples        = in.samples,
      .regions        = locally ? m_localExposure.regions() : uint64_t(0),
      .guideSamples   = samplesMap ? in.guideSamples : 0u,
      .maxSamples     = in.maxSamples,
      .keepThreshold  = in.keepThreshold,
      .pad            = 0.0f,
  };
  m_timer.begin(cmd);
  m_pipeline.dispatch(cmd, writes, &push, in.extent, kGroupSize);
  m_timer.end(cmd);
}

}  // namespace fv::render
