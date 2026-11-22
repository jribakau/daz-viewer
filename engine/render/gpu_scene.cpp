#include "engine/render/gpu_scene.hpp"

#include "engine/render/blas_layout.hpp"
#include "engine/render/device.hpp"
#include "engine/render/scene_lights.hpp"
#include "engine/render/scene_textures.hpp"
#include "engine/render/strand_settle.hpp"
#include "engine/render/shaders/shader_io.h"

#include <nvutils/logger.hpp>
#include <nvvk/acceleration_structures.hpp>

#include <volk.h>
#include <vulkan/utility/vk_format_utils.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <map>
#include <optional>
#include <span>

namespace fv::render {

namespace {

static_assert(uint32_t(scene::Material::Alpha::Opaque) == shaderio::kAlphaOpaque
              && uint32_t(scene::Material::Alpha::Mask) == shaderio::kAlphaMask
              && uint32_t(scene::Material::Alpha::Blend) == shaderio::kAlphaBlend);

constexpr VkBufferUsageFlags2 kGeometryUsage = VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT
                                               | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT
                                               | VK_BUFFER_USAGE_2_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
constexpr VkBufferUsageFlags2 kTableUsage =
    VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT;
// The TLAS's and the settling strands' BLASes', which are built again where they are
constexpr VkBuildAccelerationStructureFlagsKHR kBuildFlags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
// The BLASes that never build again, which are compacted once built (to about half their size on an RTX)
constexpr VkBuildAccelerationStructureFlagsKHR kCompactedBuildFlags =
    VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
// The BLAS bytes, as built, of a batch of the compacted BLASes: built together, then copied into their
// compacted size and freed before the next batch is built. The build holds this much (and one BLAS
// more) past what the BLASes keep, and a submission's GPU time stays short of a driver timeout; smaller
// batches wait on the GPU more often (a few ms each)
constexpr uint64_t kCompactBatchBytes = uint64_t(512) << 20;
// The scratch memory a batch's builds share, bytes: as many build side by side as fit in it (and one
// larger than it alone), nvvk's AccelerationStructureHelper's default
constexpr VkDeviceSize kCompactScratchBytes = VkDeviceSize(128) << 20;
// The materials' images: copied in, then read by the path tracer, filtered; an image in a format the
// GPU can't do all of that with is left out
constexpr VkImageUsageFlags    kImageUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
constexpr VkFormatFeatureFlags kImageFeatures =
    VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;

VkComponentSwizzle swizzleOf(uint8_t channel) {
  switch(channel) {
    case 0:
      return VK_COMPONENT_SWIZZLE_R;
    case 1:
      return VK_COMPONENT_SWIZZLE_G;
    case 2:
      return VK_COMPONENT_SWIZZLE_B;
    case 3:
      return VK_COMPONENT_SWIZZLE_A;
    case scene::Image::kZero:
      return VK_COMPONENT_SWIZZLE_ZERO;
    default:
      return VK_COMPONENT_SWIZZLE_ONE;
  }
}

// A material's texture as the shader reads it; `slots` says where each of the scene's images is in
// the set, kNoTexture for one left out
shaderio::GpuTexture gpuTexture(const scene::TextureRef& texture, const scene::RenderScene& scene, std::span<const int32_t> slots) {
  const int32_t       slot  = texture.image ? slots[*texture.image] : shaderio::kNoTexture;
  const scene::Image* image = slot != shaderio::kNoTexture ? scene.images[*texture.image].get() : nullptr;
  return {.offset      = texture.offset,
          .scale       = texture.scale,
          .rotation    = texture.rotation,
          .image       = slot,
          .decodeSrgb  = image && image->decodeSrgb ? 1u : 0u,
          .twoChannels = image && vkuFormatComponentCount(VkFormat(image->format)) == 2 ? 1u : 0u};
}

void memoryBarrier(VkCommandBuffer cmd, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
  const VkMemoryBarrier2 barrier{
      .sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
      .srcStageMask  = srcStage,
      .srcAccessMask = srcAccess,
      .dstStageMask  = dstStage,
      .dstAccessMask = dstAccess,
  };
  const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &barrier};
  vkCmdPipelineBarrier2(cmd, &dependency);
}

// AS builds that reuse one scratch buffer must not overlap
void buildToBuildBarrier(VkCommandBuffer cmd) {
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
}

// The uploads ran in earlier submissions on this queue: the barrier's first scope reaches them
void copiesToBuildsBarrier(VkCommandBuffer cmd) {
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT);
}

template <typename T>
std::span<const std::byte> bytesOf(const std::vector<T>& values) {
  return std::as_bytes(std::span(values));
}

// An image of a material's on the GPU: all its levels, sampled
VkImageCreateInfo imageInfoOf(const scene::Image& image) {
  return {
      .sType       = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .imageType   = VK_IMAGE_TYPE_2D,
      .format      = VkFormat(image.format),
      .extent      = {image.width, image.height, 1},
      .mipLevels   = uint32_t(image.levels.size()),
      .arrayLayers = 1,
      .samples     = VK_SAMPLE_COUNT_1_BIT,
      .tiling      = VK_IMAGE_TILING_OPTIMAL,
      .usage       = kImageUsage,
  };
}

// The settling strands' tables: their buffers, in this order, and the bytes of each (a table of none
// still takes a few: Vulkan refuses a buffer of no size)
constexpr size_t                  kSettleTables    = 14;
constexpr size_t                  kLeastTableBytes = 4;
std::array<size_t, kSettleTables> settleTableBytes(const SettleTables& settle) {
  const size_t points = settle.position.size() * sizeof(glm::vec4), cage = settle.cage.size() * sizeof(glm::vec4);
  std::array<size_t, kSettleTables> bytes = {settle.chains.size() * sizeof(shaderio::GpuSettleChain),
                                             settle.dynamics.size() * sizeof(shaderio::GpuSettleDynamics),
                                             points,
                                             points,
                                             points,
                                             points,
                                             settle.cageOf.size() * sizeof(uint32_t),
                                             cage,
                                             cage,
                                             settle.strands.size() * sizeof(shaderio::GpuRibbonStrand),
                                             settle.sets.size() * sizeof(shaderio::GpuRibbonSet),
                                             settle.pointCage.size() * sizeof(uint32_t),
                                             settle.halfWidth.size() * sizeof(float),
                                             settle.shift.size() * sizeof(glm::vec2)};
  for(size_t& b : bytes)
    b = std::max(b, kLeastTableBytes);
  return bytes;
}

}  // namespace

namespace {
// The texels, or BC blocks, normalSlopeVariance reads across each axis of a map at most: its finest
// relief counts as a pixel's samples meet it, within about 2% of the variance (the old renderer's)
constexpr uint32_t kSlopeGrid = 64;
// The steepest slope a texel counts for (76 degrees): past it, or past the unit circle, a texel is an
// encoding's error, not a cliff (the old renderer's)
constexpr float kMaxNormalSlope = 4.0f;
// BC5 is two BC4 blocks, red's then green's, each of 4 x 4 texels in 8 bytes: two 8-bit endpoints,
// then a 3-bit index a texel into the eight values they span
constexpr size_t   kBc4BlockBytes  = 8;
constexpr uint32_t kBcBlockSide    = 4;
constexpr uint32_t kBcBlockTexels  = kBcBlockSide * kBcBlockSide;
constexpr size_t   kBc4Endpoints   = 2;
constexpr uint32_t kBc4IndexBits   = 3;
constexpr uint32_t kBc4IndexMask   = 7;
constexpr float    kUnormMax       = 255.0f;
constexpr uint32_t kChannelsOfRgba = 4;

// A BC4 UNORM block's sixteen values: six values between its endpoints where the first is larger, else
// four, then 0 and 1
std::array<float, kBcBlockTexels> decodeBc4(const std::byte* block) {
  std::array<float, kBc4IndexMask + 1> e{};
  const auto first = std::to_integer<uint8_t>(block[0]), second = std::to_integer<uint8_t>(block[1]);
  e[0]                 = float(first) / kUnormMax;
  e[1]                 = float(second) / kUnormMax;
  const uint32_t steps = first > second ? 7 : 5;  // the endpoints' span cut into
  for(uint32_t i = 1; i < steps; ++i)
    e[i + 1] = (float(steps - i) * e[0] + float(i) * e[1]) / float(steps);
  if(steps == 5) {
    e[6] = 0.0f;
    e[7] = 1.0f;
  }
  uint64_t bits = 0;
  for(size_t i = kBc4Endpoints; i < kBc4BlockBytes; ++i)
    bits |= uint64_t(std::to_integer<uint8_t>(block[i])) << (8 * (i - kBc4Endpoints));
  std::array<float, kBcBlockTexels> out{};
  for(uint32_t t = 0; t < kBcBlockTexels; ++t)
    out[t] = e[(bits >> (kBc4IndexBits * t)) & kBc4IndexMask];
  return out;
}
}  // namespace

float normalSlopeVariance(const scene::Image& image) {
  const auto format = VkFormat(image.format);
  if(image.levels.empty() || image.width == 0 || image.height == 0)
    return -1.0f;
  // a texel as the shader reads it: its channels 0..1 through the swizzle, x and y from -1 to 1, z
  // made from them for two channels; its slopes x/z and y/z, its steepness bounded
  const bool two    = vkuFormatComponentCount(format) == 2;
  double     sum[2] = {}, square[2] = {};
  uint64_t   count = 0;
  const auto add   = [&](const std::array<float, kChannelsOfRgba>& texel) {
    const auto channel = [&](size_t c) {
      const uint8_t from = image.swizzle[c];
      return from < kChannelsOfRgba ? texel[from] : from == scene::Image::kOne ? 1.0f : 0.0f;
    };
    const float x = channel(0) * 2.0f - 1.0f, y = channel(1) * 2.0f - 1.0f, z = channel(2) * 2.0f - 1.0f;
    const float steepest2 = kMaxNormalSlope * kMaxNormalSlope;
    const float z2 = two ? std::max(1.0f - x * x - y * y, 1.0f / (1.0f + steepest2)) : std::max(z * z, (x * x + y * y) / steepest2);
    const float slope[2] = {x / std::sqrt(z2), y / std::sqrt(z2)};
    for(int c = 0; c < 2; ++c) {
      sum[c] += slope[c];
      square[c] += double(slope[c]) * slope[c];
    }
    ++count;
  };
  const std::vector<std::byte>& level = image.levels[0];
  switch(format) {
    case VK_FORMAT_BC5_UNORM_BLOCK: {
      const uint32_t bw = (image.width + kBcBlockSide - 1) / kBcBlockSide, bh = (image.height + kBcBlockSide - 1) / kBcBlockSide;
      if(level.size() < size_t(bw) * bh * 2 * kBc4BlockBytes)
        return -1.0f;
      const uint32_t nx = std::min(bw, kSlopeGrid), ny = std::min(bh, kSlopeGrid);
      for(uint32_t j = 0; j < ny; ++j)
        for(uint32_t i = 0; i < nx; ++i) {
          const size_t     bx = size_t(i) * bw / nx, by = size_t(j) * bh / ny;
          const std::byte* block = level.data() + (by * bw + bx) * 2 * kBc4BlockBytes;
          const auto       red = decodeBc4(block), green = decodeBc4(block + kBc4BlockBytes);
          for(uint32_t t = 0; t < kBcBlockTexels; ++t)
            add({red[t], green[t], 0.0f, 1.0f});
        }
      break;
    }
    case VK_FORMAT_R8G8_UNORM:
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_UNORM: {
      const size_t channels = vkuFormatComponentCount(format);
      if(level.size() < size_t(image.width) * image.height * channels)
        return -1.0f;
      const uint32_t nx = std::min(image.width, kSlopeGrid), ny = std::min(image.height, kSlopeGrid);
      for(uint32_t j = 0; j < ny; ++j)
        for(uint32_t i = 0; i < nx; ++i) {
          // the centres of the grid's cells
          const size_t x = (size_t(i) * 2 + 1) * image.width / (2 * nx), y = (size_t(j) * 2 + 1) * image.height / (2 * ny);
          const std::byte* p    = level.data() + (y * image.width + x) * channels;
          const auto       unit = [&](size_t c) { return float(std::to_integer<uint8_t>(p[c])) / kUnormMax; };
          if(channels == 2)
            add({unit(0), unit(1), 0.0f, 1.0f});
          else if(format == VK_FORMAT_B8G8R8A8_UNORM)
            add({unit(2), unit(1), unit(0), unit(3)});
          else
            add({unit(0), unit(1), unit(2), unit(3)});
        }
      break;
    }
    default:
      return -1.0f;
  }
  if(count == 0)
    return -1.0f;
  double variance = 0.0;
  for(int c = 0; c < 2; ++c) {
    const double mean = sum[c] / double(count);
    variance += std::max(square[c] / double(count) - mean * mean, 0.0);
  }
  return float(0.5 * variance);  // along each axis: the two axes' mean
}

bool stopsEveryRay(const scene::Material& material, const scene::RenderScene& scene, std::span<const int32_t> slots) {
  using Alpha = scene::Material::Alpha;
  if(material.alpha == Alpha::Opaque)
    return true;
  if(const std::optional<uint32_t> image = material.baseColorTexture.image; image && slots[*image] != shaderio::kNoTexture) {
    // its alpha is 1 only where the swizzle says so, or takes the format's alpha and it has none
    constexpr uint8_t   kAlphaChannel = 3;
    const scene::Image& read          = *scene.images[*image];
    const uint8_t       from          = read.swizzle[kAlphaChannel];
    if(from != scene::Image::kOne && (from != kAlphaChannel || vkuFormatHasAlpha(VkFormat(read.format))))
      return false;
  }
  return material.baseColor.w >= (material.alpha == Alpha::Mask ? material.alphaCutoff : 1.0f);
}

struct GpuScene::Textures {
  Textures(VkDevice device, nvvk::ResourceAllocator& alloc)
      : device(device)
      , alloc(&alloc) {}
  Textures(const Textures&)            = delete;
  Textures& operator=(const Textures&) = delete;
  ~Textures() {
    for(nvvk::Image& image : images)
      alloc->destroyImage(image);
    vkDestroyDescriptorPool(device, pool, nullptr);  // and its set
    vkDestroyDescriptorSetLayout(device, layout, nullptr);
    vkDestroySampler(device, sampler, nullptr);
  }

  /// Where each of `scene`'s images is in the set, if it holds every one of them
  std::optional<std::vector<int32_t>> slotsOf(const scene::RenderScene& scene) const {
    std::vector<int32_t> slots;
    for(const std::shared_ptr<const scene::Image>& image : scene.images) {
      const auto found = slotOf.find(image);
      if(found == slotOf.end())
        return std::nullopt;
      slots.push_back(found->second);
    }
    return slots;
  }

  VkDevice                 device = VK_NULL_HANDLE;
  nvvk::ResourceAllocator* alloc  = nullptr;
  std::vector<nvvk::Image> images;  // one a slot
  VkSampler                sampler = VK_NULL_HANDLE;
  VkDescriptorSetLayout    layout  = VK_NULL_HANDLE;
  VkDescriptorPool         pool    = VK_NULL_HANDLE;
  VkDescriptorSet          set     = VK_NULL_HANDLE;
  uint64_t                 bytes   = 0;  // their levels', as uploaded
  uint64_t                 memory  = 0;  // the GPU memory their images hold
  // each image of the scene they were made for, and its slot (kNoTexture for one left out): by its
  // owner, so an image freed since is never taken for another made where it was
  std::map<std::weak_ptr<const scene::Image>, int32_t, std::owner_less<>> slotOf;
};

struct GpuScene::Pending {
  const scene::RenderScene*       scene = nullptr;
  std::vector<int32_t>            slots;  // where each of the scene's images is in the textures' set
  std::vector<size_t>             kept;   // each slot's image, for textures made anew
  std::shared_ptr<const Textures> reuse;  // a scene before's, taken whole; none to make its own
  // where each vertex set and each part's triangles go among the geometry's buffers' elements, packed
  // one after the other, and how many each buffer holds
  std::vector<size_t> vertexOffset, normalOffset, texCoordOffset, tangentOffset, indexOffset;
  size_t              vertices = 0, normals = 0, texCoords = 0, tangents = 0, indices = 0;
  BlasLayout          layout;
  // a layout BLAS's build each, its geometry's addresses from its buffers' starts until create()
  std::vector<nvvk::AccelerationStructureBuildData> blasBuilds;
  std::vector<uint32_t>                             compacted;       // the BLASes built in batches and compacted
  std::vector<uint32_t>                             settlingBlases;  // the BLASes of settling strands
  nvvk::AccelerationStructureBuildData              tlasBuild{.asType = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR};
  // the tables, kept until they are copied in; the instances' BLASes until they are where they stay
  std::vector<VkAccelerationStructureInstanceKHR> instances;
  std::vector<shaderio::GpuPart>                  parts;
  std::vector<shaderio::GpuMaterial>              materials;
  SceneLights                                     lights;
  SettleTables                                    settle;
  VkDeviceSize                                    scratchAlignment = 0;
  VkDeviceSize scratchSize      = 0;  // the settling BLASes' and the TLAS's builds' (m_scratch)
  VkDeviceSize batchScratchSize = 0;  // a batch of the compacted BLASes' builds'
  MemoryNeed   need;
};

GpuScene::GpuScene() = default;

GpuScene::~GpuScene() {
  destroy();
}

void GpuScene::destroy() {
  if(m_alloc) {
    for(nvvk::AccelerationStructure& blas : m_blases)
      m_alloc->destroyAcceleration(blas);
    m_alloc->destroyAcceleration(m_tlas);
    for(nvvk::Buffer* buffer : buffers())
      m_alloc->destroyBuffer(*buffer);
  }
  m_blases.clear();
  m_lightCount        = 0;
  m_emitterCount      = 0;
  m_settleChains      = 0;
  m_ribbonStrandCount = 0;
  m_settleBlasBuilds.clear();
  m_tlasBuild = {.asType = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR};
  m_textures.reset();  // freed with the last scene that reads them
  m_madeTextures = false;
  m_device       = VK_NULL_HANDLE;
  m_pending.reset();
  m_hitOwners = {};
  m_tlas      = {};
  m_stats     = {};
  m_alloc     = nullptr;
}

VkDescriptorSet GpuScene::textureSet() const {
  return m_textures ? m_textures->set : VK_NULL_HANDLE;
}

uint64_t GpuScene::textureMemoryBytes() const {
  return m_textures ? memoryOf(*m_textures) : 0;
}

uint64_t GpuScene::memoryOf(const Textures& textures) {
  return textures.memory;
}

uint64_t GpuScene::memoryBytes() const {
  uint64_t bytes = m_tlas.buffer.bufferSize;
  for(const nvvk::Buffer* buffer : buffers())
    bytes += buffer->bufferSize;
  for(const nvvk::AccelerationStructure& blas : m_blases)
    bytes += blas.buffer.bufferSize;
  return bytes;
}

const MemoryNeed& GpuScene::need() const {
  static const MemoryNeed kNone;
  return m_pending ? m_pending->need : kNone;
}

bool GpuScene::takesTextures() const {
  return m_pending && m_pending->reuse;
}

std::string GpuScene::plan(const Device& device, const scene::RenderScene& scene, std::shared_ptr<const Textures> reuse) {
  destroy();
  if(std::string problem = scene.firstProblem(); !problem.empty())
    return problem;
  if(scene.images.size() > kMaxTextures)
    return std::format("it has {} textures, past the {} a scene may have", scene.images.size(), kMaxTextures);
  m_pending              = std::make_unique<Pending>();
  Pending&       pending = *m_pending;
  MemoryNeed&    need    = pending.need;
  const VkDevice dev     = device.context().getDevice();
  m_device               = dev;
  pending.scene          = &scene;
  auto fail              = [&](std::string why) {
    destroy();
    return why;
  };

  // The images the GPU can read, each a slot in the textures' set; the rest are left out, their
  // materials read without them. A scene built before's, where they hold every one of these (an
  // edit's: moving props leaves their images as they were), so they don't go up again
  std::vector<int32_t>& slots = pending.slots;
  std::vector<size_t>&  kept  = pending.kept;
  slots.assign(scene.images.size(), shaderio::kNoTexture);
  if(std::optional<std::vector<int32_t>> reused = reuse ? reuse->slotsOf(scene) : std::nullopt) {
    slots         = std::move(*reused);
    pending.reuse = std::move(reuse);
  }
  for(size_t i = 0; i < scene.images.size() && !pending.reuse; ++i) {
    const auto         format = VkFormat(scene.images[i]->format);
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(device.context().getPhysicalDevice(), format, &properties);
    if((properties.optimalTilingFeatures & kImageFeatures) != kImageFeatures) {
      LOGW("GPU scene: texture %zu is in %s, which this GPU can't sample: its materials read without it\n", i,
           string_VkFormat(format));
      continue;
    }
    slots[i] = int32_t(kept.size());
    kept.push_back(i);
  }
  for(const size_t i : kept) {
    const scene::Image& image  = *scene.images[i];
    const auto          format = VkFormat(image.format);
    const VkExtent3D    block  = vkuFormatTexelBlockExtent(format);
    const uint32_t      bytes  = vkuFormatTexelBlockSize(format);
    for(uint32_t level = 0; level < image.levels.size(); ++level) {
      const uint32_t     w = std::max(image.width >> level, 1u), h = std::max(image.height >> level, 1u);
      const VkDeviceSize expected =
          VkDeviceSize((w + block.width - 1) / block.width) * ((h + block.height - 1) / block.height) * bytes;
      if(image.levels[level].size() != expected)
        return fail(std::format("image {}'s level {} is {} bytes, where its {} x {} in {} take {}", i, level,
                                image.levels[level].size(), w, h, string_VkFormat(format), expected));
    }
    const VkImageCreateInfo               imageInfo = imageInfoOf(image);
    const VkDeviceImageMemoryRequirements wanted{.sType       = VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS,
                                                 .pCreateInfo = &imageInfo};
    VkMemoryRequirements2                 requirements{.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    vkGetDeviceImageMemoryRequirements(dev, &wanted, &requirements);
    need.textures += requirements.memoryRequirements.size;
  }

  // Where every vertex set and every part's triangles go, packed one after the other. A set without
  // normals, texture coordinates or tangents takes no room among them.
  pending.vertexOffset.resize(scene.vertices.size());
  pending.normalOffset.resize(scene.vertices.size());
  pending.texCoordOffset.resize(scene.vertices.size());
  pending.tangentOffset.resize(scene.vertices.size());
  pending.indexOffset.resize(scene.parts.size());
  for(size_t v = 0; v < scene.vertices.size(); ++v) {
    pending.vertexOffset[v]   = pending.vertices;
    pending.normalOffset[v]   = pending.normals;
    pending.texCoordOffset[v] = pending.texCoords;
    pending.tangentOffset[v]  = pending.tangents;
    pending.vertices += scene.vertices[v].positions.size();
    pending.normals += scene.vertices[v].normals.size();
    pending.texCoords += scene.vertices[v].texCoords.size();
    pending.tangents += scene.vertices[v].tangents.size();
  }
  for(size_t p = 0; p < scene.parts.size(); ++p) {
    pending.indexOffset[p] = pending.indices;
    pending.indices += scene.parts[p].indices.size();
  }
  need.buffers += pending.vertices * sizeof(glm::vec3) + pending.normals * sizeof(glm::vec3)
                  + pending.texCoords * sizeof(glm::vec2) + pending.tangents * sizeof(glm::vec4)
                  + pending.indices * sizeof(uint32_t);

  // The settling strands' tables (strand_settle.hpp), where their ribbons are among the vertices
  pending.settle = settleTables(scene, pending.vertexOffset, pending.normalOffset);
  if(!pending.settle.chains.empty()) {
    for(const size_t bytes : settleTableBytes(pending.settle))
      need.buffers += bytes;
    m_settleChains      = uint32_t(pending.settle.chains.size());
    m_ribbonStrandCount = uint32_t(pending.settle.strands.size());
  }

  // One BLAS a layout entry, each part one of its geometries, at its place in the geometry's buffers
  // (create() adds the buffers' addresses). Those that never build again are compacted.
  VkPhysicalDeviceAccelerationStructurePropertiesKHR asProperties{
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
  VkPhysicalDeviceProperties2 properties{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &asProperties};
  vkGetPhysicalDeviceProperties2(device.context().getPhysicalDevice(), &properties);
  pending.scratchAlignment = asProperties.minAccelerationStructureScratchOffsetAlignment;
  const auto aligned       = [&](VkDeviceSize bytes) {
    return (bytes + pending.scratchAlignment - 1) / pending.scratchAlignment * pending.scratchAlignment;
  };
  pending.layout           = layOutBlases(scene);
  const BlasLayout& layout = pending.layout;
  pending.blasBuilds.resize(layout.blases.size());
  std::vector<uint64_t> compactedSizes;  // as built, in the order they are
  VkDeviceSize          batchScratch = 0, largestScratch = 0;
  for(size_t b = 0; b < layout.blases.size(); ++b) {
    const bool settling = layout.blases[b].settles && settles();
    (settling ? pending.settlingBlases : pending.compacted).push_back(uint32_t(b));
    nvvk::AccelerationStructureBuildData& build = pending.blasBuilds[b];
    build.asType                                = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    for(const uint32_t p : layout.blases[b].parts) {
      const scene::Part& part = scene.parts[p];
      // a part a ray may go through gives the ray queries its hits to test (path_trace.slang's alpha
      // tests), each once: a test drawn twice would keep it twice as often
      VkAccelerationStructureGeometryKHR geometry{
          .sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
          .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
          .flags        = VkGeometryFlagsKHR(stopsEveryRay(scene.materials[part.material], scene, slots) ?
                                                 VK_GEOMETRY_OPAQUE_BIT_KHR :
                                                 VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR),
      };
      geometry.geometry.triangles = {
          .sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
          .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
          .vertexData   = {.deviceAddress = VkDeviceAddress(pending.vertexOffset[part.vertices] * sizeof(glm::vec3))},
          .vertexStride = sizeof(glm::vec3),
          .maxVertex    = uint32_t(scene.vertices[part.vertices].positions.size() - 1),
          .indexType    = VK_INDEX_TYPE_UINT32,
          .indexData    = {.deviceAddress = VkDeviceAddress(pending.indexOffset[p] * sizeof(uint32_t))},
      };
      build.addGeometry(geometry, {.primitiveCount = uint32_t(part.triangleCount())});
    }
    const VkAccelerationStructureBuildSizesInfoKHR sizes =
        build.finalizeGeometry(dev, settling ? kBuildFlags : kCompactedBuildFlags);
    need.blases += sizes.accelerationStructureSize;
    if(settling)
      pending.scratchSize = std::max(pending.scratchSize, sizes.buildScratchSize);
    else {
      compactedSizes.push_back(sizes.accelerationStructureSize);
      batchScratch += aligned(sizes.buildScratchSize);
      largestScratch = std::max(largestScratch, aligned(sizes.buildScratchSize));
    }
  }
  need.compaction = compactionOverlap(compactedSizes, kCompactBatchBytes);
  // a batch's builds side by side in its scratch, as many as fit (AccelerationStructureBuilder::getScratchSize)
  pending.batchScratchSize = batchScratch <= kCompactScratchBytes ? batchScratch : std::max(largestScratch, kCompactScratchBytes);

  // The TLAS's instances, each BLAS's reference written once it is where it stays (writeInstances); a
  // part's table entry is its instance's custom index plus its geometry index
  std::vector<VkAccelerationStructureInstanceKHR>& instances = pending.instances;
  instances.reserve(layout.instances.size());
  for(const BlasLayout::Instance& placed : layout.instances) {
    VkAccelerationStructureInstanceKHR instance{};
    instance.transform           = nvvk::toTransformMatrixKHR(placed.toWorld);
    instance.instanceCustomIndex = layout.blases[placed.blas].firstEntry;
    // what settles isn't seen by the strands' collisions (shaders/strand_settle.h); every ray of the
    // path tracer sees both
    instance.mask = layout.blases[placed.blas].settles && settles() ? shaderio::kSettlingMask : shaderio::kSettleCollisionMask;
    instance.instanceShaderBindingTableRecordOffset = 0;
    instance.flags                                  = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    instances.push_back(instance);
  }
  need.buffers += instances.size() * sizeof(VkAccelerationStructureInstanceKHR);
  nvvk::AccelerationStructureBuildData& tlasBuild = pending.tlasBuild;
  tlasBuild.addGeometry(tlasBuild.makeInstanceGeometry(instances.size(), 0));  // create() puts the instances' address
  const VkAccelerationStructureBuildSizesInfoKHR tlasSizes = tlasBuild.finalizeGeometry(dev, kBuildFlags);
  pending.scratchSize                                      = std::max(pending.scratchSize, tlasSizes.buildScratchSize);
  need.tlas                                                = tlasSizes.accelerationStructureSize;
  need.scratch                                             = pending.scratchSize + pending.batchScratchSize;

  // The lights, and the emitting triangles as placed, each emissive texture's mean measured once
  std::vector<glm::vec3> means(scene.images.size(), glm::vec3(1.0f));
  std::vector<bool>      measured(scene.images.size(), false);
  for(const scene::Material& m : scene.materials)
    if(const std::optional<uint32_t> image = m.emissiveTexture.image; m.emits() && image && !measured[*image]) {
      measured[*image] = true;
      means[*image]    = slots[*image] == shaderio::kNoTexture ? glm::vec3(1.0f) : imageMean(*scene.images[*image]);
    }
  pending.lights            = gatherLights(scene, layout, means);
  const SceneLights& lights = pending.lights;
  m_lightCount              = uint32_t(lights.lights.size());
  m_emitterCount            = uint32_t(lights.emitters.size());
  need.buffers += lights.lights.size() * sizeof(shaderio::GpuLight) + lights.profiles.size() * sizeof(float);
  if(!lights.emitters.empty())
    need.buffers += lights.emitters.size() * sizeof(shaderio::GpuEmitter) + lights.instanceEmitters.size() * sizeof(uint32_t);
  m_hitOwners = hitOwners(layout, scene);  // what placed what each instance draws, for a pick to say

  // The materials, and the part table's room (create() writes it, with the buffers' addresses)
  std::vector<shaderio::GpuMaterial>& materials = pending.materials;
  // each normal map's relief measured once, however many materials read it: -1 not known, 0 for a
  // material without one (its normal is its smooth one)
  std::vector<std::optional<float>> slopes(scene.images.size());
  const auto                        reliefOf = [&](const scene::Material& m) {
    const std::optional<uint32_t> image = m.normalTexture.image;
    if(!image || slots[*image] == shaderio::kNoTexture)
      return 0.0f;
    if(!slopes[*image])
      slopes[*image] = normalSlopeVariance(*scene.images[*image]);
    return *slopes[*image] < 0.0f ? -1.0f : *slopes[*image] * m.normalScale * m.normalScale;
  };
  for(const scene::Material& m : scene.materials)
    materials.push_back({.baseColor                 = m.baseColor,
                         .metallic                  = m.metallic,
                         .roughness                 = m.roughness,
                         .normalScale               = m.normalScale,
                         .alphaCutoff               = m.alphaCutoff,
                         .baseColorTexture          = gpuTexture(m.baseColorTexture, scene, slots),
                         .metallicRoughnessTexture  = gpuTexture(m.metallicRoughnessTexture, scene, slots),
                         .normalTexture             = gpuTexture(m.normalTexture, scene, slots),
                         .alpha                     = uint32_t(m.alpha),
                         .film                      = m.film ? 1u : 0u,
                         .woven                     = m.woven ? 1u : 0u,
                         .ior                       = m.ior,
                         .specularColor             = glm::vec4(m.specularColor, m.specular),
                         .specularTexture           = gpuTexture(m.specularTexture, scene, slots),
                         .specularColorTexture      = gpuTexture(m.specularColorTexture, scene, slots),
                         .specular2                 = m.specular2,
                         .specular2Roughness        = m.specular2Roughness,
                         .normalSlopeVariance       = reliefOf(m),
                         .pad1                      = 0.0f,
                         .specular2Texture          = gpuTexture(m.specular2Texture, scene, slots),
                         .specular2RoughnessTexture = gpuTexture(m.specular2RoughnessTexture, scene, slots),
                         .emissive                  = glm::vec4(m.emissive, m.emitsFrontOnly ? 1.0f : 0.0f),
                         .emissiveTexture           = gpuTexture(m.emissiveTexture, scene, slots)});
  need.buffers += materials.size() * sizeof(shaderio::GpuMaterial) + layout.entries.size() * sizeof(shaderio::GpuPart);
  return {};
}

std::string GpuScene::create(nvvk::ResourceAllocator& alloc, std::vector<Upload>& uploads) {
  if(!m_pending)
    return "the scene's GPU build wasn't planned";
  Pending&                  pending = *m_pending;
  const scene::RenderScene& scene   = *pending.scene;
  const BlasLayout&         layout  = pending.layout;
  m_alloc                           = &alloc;
  auto fail                         = [&](std::string_view what, VkResult result) {
    destroy();
    return std::format("{} ({})", what, string_VkResult(result));
  };

  VkResult r = alloc.createBuffer(m_positions, pending.vertices * sizeof(glm::vec3), kGeometryUsage);
  if(r == VK_SUCCESS && pending.normals > 0)
    r = alloc.createBuffer(m_normals, pending.normals * sizeof(glm::vec3), kTableUsage);
  if(r == VK_SUCCESS && pending.texCoords > 0)
    r = alloc.createBuffer(m_texCoords, pending.texCoords * sizeof(glm::vec2), kTableUsage);
  if(r == VK_SUCCESS && pending.tangents > 0)
    r = alloc.createBuffer(m_tangents, pending.tangents * sizeof(glm::vec4), kTableUsage);
  if(r == VK_SUCCESS)
    r = alloc.createBuffer(m_indices, pending.indices * sizeof(uint32_t), kGeometryUsage);
  if(r != VK_SUCCESS)
    return fail("the scene's geometry doesn't fit in GPU memory", r);
  auto positionsOf = [&](uint32_t set) {
    return m_positions.address + VkDeviceAddress(pending.vertexOffset[set] * sizeof(glm::vec3));
  };
  auto normalsOf = [&](uint32_t set) {  // 0 for a set shaded flat
    return scene.vertices[set].normals.empty() ?
               VkDeviceAddress(0) :
               m_normals.address + VkDeviceAddress(pending.normalOffset[set] * sizeof(glm::vec3));
  };
  auto texCoordsOf = [&](uint32_t set) {  // 0 for a set without
    return scene.vertices[set].texCoords.empty() ?
               VkDeviceAddress(0) :
               m_texCoords.address + VkDeviceAddress(pending.texCoordOffset[set] * sizeof(glm::vec2));
  };
  auto tangentsOf = [&](uint32_t set) {  // 0 for a set without
    return scene.vertices[set].tangents.empty() ?
               VkDeviceAddress(0) :
               m_tangents.address + VkDeviceAddress(pending.tangentOffset[set] * sizeof(glm::vec4));
  };
  auto indicesOf = [&](size_t part) {
    return m_indices.address + VkDeviceAddress(pending.indexOffset[part] * sizeof(uint32_t));
  };

  // The settling strands' tables, in settleTableBytes' order
  const SettleTables& settle = pending.settle;
  if(settles()) {
    const std::array<size_t, kSettleTables>        bytes  = settleTableBytes(settle);
    const std::array<nvvk::Buffer*, kSettleTables> tables = {
        &m_settleChainBuffer, &m_settleDynamics,  &m_settlePosition,  &m_settlePrevious, &m_settleInitial,
        &m_settleRest,        &m_settleCageOf,    &m_settleCage,      &m_settleRestCage, &m_ribbonStrands,
        &m_ribbonSets,        &m_ribbonPointCage, &m_ribbonHalfWidth, &m_ribbonShift};
    for(size_t t = 0; t < kSettleTables && r == VK_SUCCESS; ++t)
      r = alloc.createBuffer(*tables[t], bytes[t], kTableUsage | VK_BUFFER_USAGE_2_TRANSFER_SRC_BIT);
    if(r != VK_SUCCESS)
      return fail("the settling strands' tables don't fit in GPU memory", r);
  }

  // The BLASes' geometry where it is now, and those that build again made (build() makes the rest)
  for(nvvk::AccelerationStructureBuildData& build : pending.blasBuilds)
    for(VkAccelerationStructureGeometryKHR& geometry : build.asGeometry) {
      geometry.geometry.triangles.vertexData.deviceAddress += m_positions.address;
      geometry.geometry.triangles.indexData.deviceAddress += m_indices.address;
    }
  m_blases.resize(layout.blases.size());
  for(const uint32_t b : pending.settlingBlases)
    if(r = alloc.createAcceleration(m_blases[b], pending.blasBuilds[b].makeCreateInfo()); r != VK_SUCCESS)
      return fail("a BLAS doesn't fit in GPU memory", r);

  // The TLAS's instances, written by the CPU once every BLAS is where it stays, and the TLAS
  r = alloc.createBuffer(m_instances, pending.instances.size() * sizeof(VkAccelerationStructureInstanceKHR),
                         VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_2_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
                         VMA_MEMORY_USAGE_AUTO,
                         VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
  if(r != VK_SUCCESS)
    return fail("the TLAS's instances don't fit in GPU memory", r);
  pending.tlasBuild.asGeometry[0].geometry.instances.data.deviceAddress = m_instances.address;
  if(r = alloc.createAcceleration(m_tlas, pending.tlasBuild.makeCreateInfo()); r != VK_SUCCESS)
    return fail("the TLAS doesn't fit in GPU memory", r);

  const SceneLights& lights = pending.lights;
  if(!lights.lights.empty())
    r = alloc.createBuffer(m_lights, lights.lights.size() * sizeof(shaderio::GpuLight), kTableUsage);
  if(r == VK_SUCCESS && !lights.emitters.empty())
    r = alloc.createBuffer(m_emitters, lights.emitters.size() * sizeof(shaderio::GpuEmitter), kTableUsage);
  if(r == VK_SUCCESS && !lights.emitters.empty())
    r = alloc.createBuffer(m_instanceEmitters, lights.instanceEmitters.size() * sizeof(uint32_t), kTableUsage);
  if(r == VK_SUCCESS && !lights.profiles.empty())
    r = alloc.createBuffer(m_lightProfiles, lights.profiles.size() * sizeof(float), kTableUsage);
  if(r != VK_SUCCESS)
    return fail("the scene's lights don't fit in GPU memory", r);

  // The part table, in the layout's entry order
  std::vector<shaderio::GpuPart>& parts = pending.parts;
  parts.reserve(layout.entries.size());
  const std::vector<uint32_t> props = entryProps(layout, scene);
  for(size_t e = 0; e < layout.entries.size(); ++e) {
    const uint32_t p = layout.entries[e];
    parts.push_back({.positions     = positionsOf(scene.parts[p].vertices),
                     .normals       = normalsOf(scene.parts[p].vertices),
                     .texCoords     = texCoordsOf(scene.parts[p].vertices),
                     .tangents      = tangentsOf(scene.parts[p].vertices),
                     .indices       = indicesOf(p),
                     .material      = scene.parts[p].material,
                     .emitterOffset = lights.entryEmitters[e],
                     .prop          = props[e],
                     .pad           = 0});
  }
  r = alloc.createBuffer(m_parts, parts.size() * sizeof(shaderio::GpuPart), kTableUsage);
  if(r == VK_SUCCESS)
    r = alloc.createBuffer(m_materials, pending.materials.size() * sizeof(shaderio::GpuMaterial), kTableUsage);
  if(r != VK_SUCCESS)
    return fail("the part table doesn't fit in GPU memory", r);

  if(r = alloc.createBuffer(m_scratch, pending.scratchSize, VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT,
                            VMA_MEMORY_USAGE_AUTO, {}, pending.scratchAlignment);
     r != VK_SUCCESS)
    return fail("the build's scratch memory doesn't fit in GPU memory", r);

  // The textures, unless a scene before had them: each image with all its levels, and a set that reads
  // them all through one sampler (glTF's default: linear, mipmapped, repeating)
  const std::vector<size_t>& kept = pending.kept;
  if(pending.reuse)
    m_textures = pending.reuse;
  else {
    auto textures  = std::make_shared<Textures>(m_device, alloc);
    m_textures     = textures;  // freed on a failure from here on
    m_madeTextures = true;
    for(size_t i = 0; i < scene.images.size(); ++i)
      textures->slotOf.emplace(scene.images[i], pending.slots[i]);
    const VkSamplerCreateInfo samplerInfo{.sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                                          .magFilter    = VK_FILTER_LINEAR,
                                          .minFilter    = VK_FILTER_LINEAR,
                                          .mipmapMode   = VK_SAMPLER_MIPMAP_MODE_LINEAR,
                                          .addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,
                                          .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
                                          .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
                                          .maxLod       = VK_LOD_CLAMP_NONE};
    r = vkCreateSampler(m_device, &samplerInfo, nullptr, &textures->sampler);
    if(r == VK_SUCCESS)
      r = makeTextureSetLayout(m_device, textures->layout);
    if(r == VK_SUCCESS)
      r = makeTextureSet(m_device, textures->layout, uint32_t(kept.size()), textures->pool, textures->set);
    if(r != VK_SUCCESS)
      return fail("the scene's textures' set could not be made", r);
    textures->images.resize(kept.size());
    std::vector<VkDescriptorImageInfo> textureInfos;
    for(size_t slot = 0; slot < kept.size(); ++slot) {
      const scene::Image&         image     = *scene.images[kept[slot]];
      const VkImageCreateInfo     imageInfo = imageInfoOf(image);
      const VkImageViewCreateInfo viewInfo{
          .sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
          .viewType         = VK_IMAGE_VIEW_TYPE_2D,
          .format           = imageInfo.format,
          .components       = {swizzleOf(image.swizzle[0]), swizzleOf(image.swizzle[1]), swizzleOf(image.swizzle[2]),
                               swizzleOf(image.swizzle[3])},
          .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, imageInfo.mipLevels, 0, 1},
      };
      if(r = alloc.createImage(textures->images[slot], imageInfo, viewInfo); r != VK_SUCCESS)
        return fail("the scene's textures don't fit in GPU memory", r);
      for(const std::vector<std::byte>& level : image.levels)
        textures->bytes += level.size();
      VmaAllocationInfo allocation{};
      vmaGetAllocationInfo(alloc, textures->images[slot].allocation, &allocation);
      textures->memory += allocation.size;
      textureInfos.push_back({.sampler     = textures->sampler,
                              .imageView   = textures->images[slot].descriptor.imageView,
                              .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
    }
    if(!textureInfos.empty()) {
      const VkWriteDescriptorSet write{.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                       .dstSet          = textures->set,
                                       .dstBinding      = 0,
                                       .descriptorCount = uint32_t(textureInfos.size()),
                                       .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                       .pImageInfo      = textureInfos.data()};
      vkUpdateDescriptorSets(m_device, 1, &write, 0, nullptr);
    }
  }

  // What the caller copies in: each vertex set and part's triangles where they were placed above, the
  // tables, and each image's levels
  uploads.clear();
  uploads.reserve(scene.vertices.size() * 4 + scene.parts.size() + 6);
  for(size_t v = 0; v < scene.vertices.size(); ++v) {
    const scene::Vertices& set = scene.vertices[v];
    uploads.push_back({m_positions.buffer, VkDeviceSize(pending.vertexOffset[v] * sizeof(glm::vec3)), bytesOf(set.positions)});
    if(!set.normals.empty())
      uploads.push_back({m_normals.buffer, VkDeviceSize(pending.normalOffset[v] * sizeof(glm::vec3)), bytesOf(set.normals)});
    if(!set.texCoords.empty())
      uploads.push_back({m_texCoords.buffer, VkDeviceSize(pending.texCoordOffset[v] * sizeof(glm::vec2)), bytesOf(set.texCoords)});
    if(!set.tangents.empty())
      uploads.push_back({m_tangents.buffer, VkDeviceSize(pending.tangentOffset[v] * sizeof(glm::vec4)), bytesOf(set.tangents)});
  }
  for(size_t p = 0; p < scene.parts.size(); ++p)
    uploads.push_back({m_indices.buffer, VkDeviceSize(pending.indexOffset[p] * sizeof(uint32_t)), bytesOf(scene.parts[p].indices)});
  if(settles()) {
    uploads.push_back({m_settleChainBuffer.buffer, 0, bytesOf(settle.chains)});
    uploads.push_back({m_settleDynamics.buffer, 0, bytesOf(settle.dynamics)});
    for(nvvk::Buffer* points : {&m_settlePosition, &m_settlePrevious, &m_settleInitial})
      uploads.push_back({points->buffer, 0, bytesOf(settle.position)});
    uploads.push_back({m_settleRest.buffer, 0, bytesOf(settle.rest)});
    uploads.push_back({m_settleCageOf.buffer, 0, bytesOf(settle.cageOf)});
    uploads.push_back({m_settleCage.buffer, 0, bytesOf(settle.cage)});
    uploads.push_back({m_settleRestCage.buffer, 0, bytesOf(settle.cage)});
    uploads.push_back({m_ribbonStrands.buffer, 0, bytesOf(settle.strands)});
    uploads.push_back({m_ribbonSets.buffer, 0, bytesOf(settle.sets)});
    uploads.push_back({m_ribbonPointCage.buffer, 0, bytesOf(settle.pointCage)});
    uploads.push_back({m_ribbonHalfWidth.buffer, 0, bytesOf(settle.halfWidth)});
    uploads.push_back({m_ribbonShift.buffer, 0, bytesOf(settle.shift)});
  }
  uploads.push_back({m_parts.buffer, 0, bytesOf(parts)});
  uploads.push_back({m_materials.buffer, 0, bytesOf(pending.materials)});
  if(!lights.lights.empty())
    uploads.push_back({m_lights.buffer, 0, bytesOf(lights.lights)});
  if(!lights.profiles.empty())
    uploads.push_back({m_lightProfiles.buffer, 0, bytesOf(lights.profiles)});
  if(!lights.emitters.empty()) {
    uploads.push_back({m_emitters.buffer, 0, bytesOf(lights.emitters)});
    uploads.push_back({m_instanceEmitters.buffer, 0, bytesOf(lights.instanceEmitters)});
  }
  for(size_t slot = 0; slot < kept.size() && m_madeTextures; ++slot) {
    const scene::Image& image  = *scene.images[kept[slot]];
    const VkExtent3D    block  = vkuFormatTexelBlockExtent(VkFormat(image.format));
    const uint32_t      levels = uint32_t(image.levels.size());
    for(uint32_t level = 0; level < levels; ++level)
      uploads.push_back({.buffer     = VK_NULL_HANDLE,
                         .offset     = 0,
                         .bytes      = image.levels[level],
                         .image      = m_textures->images[slot].image,
                         .level      = level,
                         .levels     = levels,
                         .extent     = {std::max(image.width >> level, 1u), std::max(image.height >> level, 1u)},
                         .block      = {block.width, block.height},
                         .blockBytes = vkuFormatTexelBlockSize(VkFormat(image.format))});
  }

  m_stats.triangles       = scene.placedTriangleCount();
  m_stats.parts           = uint32_t(scene.parts.size());
  m_stats.blases          = uint32_t(m_blases.size());
  m_stats.instances       = uint32_t(pending.instances.size());
  m_stats.textures        = uint32_t(m_textures->images.size());
  m_stats.lights          = m_lightCount;
  m_stats.emitters        = m_emitterCount;
  m_stats.settlingStrands = m_settleChains;
  m_stats.textureBytes    = m_textures->bytes;
  return {};
}

std::string GpuScene::build(const Run& run) {
  Pending& pending = *m_pending;
  bool     first   = true;  // the first commands to run wait for the uploads' copies
  if(std::string error = buildCompacted(run, first); !error.empty())
    return error;
  writeInstances();
  const VkResult r = run([&](VkCommandBuffer cmd) {
    if(std::exchange(first, false))
      copiesToBuildsBarrier(cmd);
    // the BLASes compacted in earlier submissions, for the builds below to read
    buildToBuildBarrier(cmd);
    for(const uint32_t b : pending.settlingBlases) {
      pending.blasBuilds[b].cmdBuildAccelerationStructure(cmd, m_blases[b].accel, m_scratch.address);
      buildToBuildBarrier(cmd);
    }
    pending.tlasBuild.cmdBuildAccelerationStructure(cmd, m_tlas.accel, m_scratch.address);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    // the images, copied in, for the path tracer to read: those it made (a scene before's are read already)
    std::vector<VkImageMemoryBarrier2> toRead;
    if(m_madeTextures)
      for(const nvvk::Image& image : m_textures->images)
        toRead.push_back({.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                          .srcStageMask        = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                          .srcAccessMask       = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                          .dstStageMask        = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          .dstAccessMask       = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                          .oldLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          .newLayout           = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                          .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                          .image               = image.image,
                          .subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, image.mipLevels, 0, 1}});
    if(!toRead.empty()) {
      const VkDependencyInfo dependency{.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                        .imageMemoryBarrierCount = uint32_t(toRead.size()),
                                        .pImageMemoryBarriers    = toRead.data()};
      vkCmdPipelineBarrier2(cmd, &dependency);
    }
    return VK_SUCCESS;
  });
  if(r != VK_SUCCESS)
    return std::format("the scene's build failed on the GPU ({})", string_VkResult(r));
  m_stats.accelerationBytes = m_tlas.buffer.bufferSize;
  for(const nvvk::AccelerationStructure& blas : m_blases)
    m_stats.accelerationBytes += blas.buffer.bufferSize;
  return {};
}

std::string GpuScene::buildCompacted(const Run& run, bool& first) {
  Pending& pending = *m_pending;
  if(pending.compacted.empty())
    return {};
  // nvvk's builder takes them as one list, and makes their BLASes as it builds them
  std::vector<nvvk::AccelerationStructureBuildData> builds;
  builds.reserve(pending.compacted.size());
  for(const uint32_t b : pending.compacted)
    builds.push_back(std::move(pending.blasBuilds[b]));
  std::vector<nvvk::AccelerationStructure> blases(builds.size());
  nvvk::AccelerationStructureBuilder       builder;
  builder.init(m_alloc);
  nvvk::Buffer scratch;
  // however it ends: each BLAS made where destroy() frees it, and what only the builds needed freed
  const auto keep = [&] {
    for(size_t i = 0; i < blases.size(); ++i)
      m_blases[pending.compacted[i]] = blases[i];
    builder.deinit();  // the BLASes as built that were compacted, if a failure left any
    m_alloc->destroyBuffer(scratch);
  };

  VkResult r = m_alloc->createBuffer(scratch, pending.batchScratchSize,
                                     VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT,
                                     VMA_MEMORY_USAGE_AUTO, {}, builder.getScratchAlignment());
  std::span<nvvk::AccelerationStructureBuildData> buildList(builds);
  std::span<nvvk::AccelerationStructure>          blasList(blases);
  // a batch at a time: its BLASes built and their compacted sizes asked for, then each copied into a
  // BLAS of that size, and the one built freed, before the next batch is built
  VkResult made = r == VK_SUCCESS ? VK_INCOMPLETE : r;
  while(made == VK_INCOMPLETE) {
    r = run([&](VkCommandBuffer cmd) {
      if(std::exchange(first, false))
        copiesToBuildsBarrier(cmd);
      made = builder.cmdCreateBlas(cmd, buildList, blasList, scratch.address, scratch.bufferSize, kCompactBatchBytes);
      return made < 0 ? made : VK_SUCCESS;
    });
    if(r != VK_SUCCESS)
      break;
    const auto compacting = std::chrono::steady_clock::now();
    r                     = run([&](VkCommandBuffer cmd) {
      const VkResult copied = builder.cmdCompactBlas(cmd, buildList, blasList);
      return copied < 0 ? copied : VK_SUCCESS;
    });
    if(r != VK_SUCCESS)
      break;
    builder.destroyNonCompactedBlas();
    m_stats.compactMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - compacting).count();
    ++m_stats.compactBatches;
  }
  const nvvk::AccelerationStructureBuilder::Stats compaction = builder.getStatistics();
  m_stats.compactedBlases                                    = uint32_t(blases.size());
  m_stats.compactedFrom                                      = compaction.totalOriginalSize;
  m_stats.compactedTo                                        = compaction.totalCompactSize;
  keep();
  if(r != VK_SUCCESS)
    return std::format("the scene's BLASes could not be built and compacted ({})", string_VkResult(r));
  return {};
}

void GpuScene::writeInstances() {
  Pending& pending = *m_pending;
  for(size_t i = 0; i < pending.instances.size(); ++i)
    pending.instances[i].accelerationStructureReference = m_blases[pending.layout.instances[i].blas].address;
  const std::span<const std::byte> bytes = bytesOf(pending.instances);
  std::memcpy(m_instances.mapping, bytes.data(), bytes.size());
  if(m_alloc->isNonCoherentlyMapped(m_instances))
    m_alloc->flushBuffer(m_instances, 0, bytes.size());
}

void GpuScene::built(double buildMs) {
  if(settles()) {
    // what builds the settling strands' BLASes again, and the TLAS over them, kept
    for(const uint32_t b : m_pending->settlingBlases)
      m_settleBlasBuilds.emplace_back(b, std::move(m_pending->blasBuilds[b]));
    m_tlasBuild = std::move(m_pending->tlasBuild);
  } else
    m_alloc->destroyBuffer(m_scratch);
  m_pending.reset();
  m_stats.buildMs = buildMs;
}

shaderio::SettlePush GpuScene::settlePush() const {
  return {.chains     = m_settleChainBuffer.address,
          .dynamics   = m_settleDynamics.address,
          .position   = m_settlePosition.address,
          .previous   = m_settlePrevious.address,
          .rest       = m_settleRest.address,
          .cageOf     = m_settleCageOf.address,
          .cage       = m_settleCage.address,
          .parts      = m_parts.address,
          .chainCount = m_settleChains};
}

shaderio::RibbonPush GpuScene::ribbonPush() const {
  return {.strands     = m_ribbonStrands.address,
          .sets        = m_ribbonSets.address,
          .cage        = m_settleCage.address,
          .pointCage   = m_ribbonPointCage.address,
          .halfWidth   = m_ribbonHalfWidth.address,
          .shift       = m_ribbonShift.address,
          .positions   = m_positions.address,
          .normals     = m_normals.address,
          .strandCount = m_ribbonStrandCount};
}

void GpuScene::recordSettleReset(VkCommandBuffer cmd) {
  // after the frames before it have read them
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
  const auto copy = [&](const nvvk::Buffer& from, const nvvk::Buffer& to) {
    const VkBufferCopy region{.size = from.bufferSize};
    vkCmdCopyBuffer(cmd, from.buffer, to.buffer, 1, &region);
  };
  copy(m_settleInitial, m_settlePosition);
  copy(m_settleInitial, m_settlePrevious);
  copy(m_settleRestCage, m_settleCage);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

void GpuScene::recordSettleBuild(VkCommandBuffer cmd) {
  // the ribbons as written, for the builds to read; the last frame's reads of the structures done
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR
                    | VK_ACCESS_2_SHADER_READ_BIT);
  for(auto& [blas, build] : m_settleBlasBuilds) {
    build.cmdBuildAccelerationStructure(cmd, m_blases[blas].accel, m_scratch.address);
    buildToBuildBarrier(cmd);
  }
  m_tlasBuild.cmdBuildAccelerationStructure(cmd, m_tlas.accel, m_scratch.address);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT);
}

}  // namespace fv::render
