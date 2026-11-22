#include "engine/render/gpu_scene.hpp"

#include "engine/render/blas_layout.hpp"
#include "engine/render/device.hpp"
#include "engine/render/scene_lights.hpp"
#include "engine/render/scene_textures.hpp"
#include "engine/render/strand_settle.hpp"
#include "engine/render/shaders/shader_io.h"
#include "engine/scene/strands.hpp"

#include <nvutils/logger.hpp>
#include <nvvk/acceleration_structures.hpp>

#include <volk.h>
#include <vulkan/utility/vk_format_utils.h>
#include <vulkan/vk_enum_string_helper.h>

#include <algorithm>
#include <array>
#include <atomic>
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

/// FNV-1a over what is given it: what a version draws, to tell it from the version before (GpuScene::m_look)
struct LookHash {
  uint64_t value = 14695981039346656037ull;
  void     add(const void* data, size_t bytes) {
    const auto* p = static_cast<const unsigned char*>(data);
    for(size_t i = 0; i < bytes; ++i)
      value = (value ^ p[i]) * 1099511628211ull;
  }
  template <class T>
  void add(const T& item) {
    add(&item, sizeof(T));
  }
  template <class T>
  void add(const std::vector<T>& items) {
    add(items.data(), items.size() * sizeof(T));
  }
};

constexpr VkBufferUsageFlags2 kGeometryUsage = VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT
                                               | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT
                                               | VK_BUFFER_USAGE_2_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
constexpr VkBufferUsageFlags2 kTableUsage =
    VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT;
constexpr VkBufferUsageFlags2 kScratchUsage = VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT;
// The TLAS's and the settling strands' BLASes', which are built again where they are
constexpr VkBuildAccelerationStructureFlagsKHR kBuildFlags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
// The BLASes that never build again, which are compacted once built (to about half their size on an RTX)
constexpr VkBuildAccelerationStructureFlagsKHR kCompactedBuildFlags =
    VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
// The BLASes an edit changed, which the next edit of a drag refits rather than builds: as built, until a
// polish builds them again compacted, refittable still, so a later drag's first edit refits that (the old
// renderer's blasCompactDeforming: about a seventh smaller once compacted). A refit's flags are its
// source's, so every BLAS that may be refitted is built with these.
constexpr VkBuildAccelerationStructureFlagsKHR kRefittableBuildFlags =
    VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR
    | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
// The settled hair's BLASes, built again where they are once settled, then compacted
constexpr VkBuildAccelerationStructureFlagsKHR kSettleBuildFlags =
    VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
// A settling set's live BLAS, built anew every frame its hair moves over the share of its strands drawn
// then: quick to build, as it is traced a frame only
constexpr VkBuildAccelerationStructureFlagsKHR kLiveBuildFlags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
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
// Where a vertex set's attributes and its parts' triangles start in its buffer: each a whole number of
// these bytes in, which every one of their element sizes divides
constexpr VkDeviceSize kSectionAlignment = 16;
// A BLAS's shape is told by this many of its vertices at most, spread over them (the old renderer's
// shapeSample): enough to tell how far a drag has moved it, few enough to look at each step
constexpr size_t kShapeSamples = 512;
// GpuScene::Settle's query pool holds one compacted size a settling BLAS
constexpr VkQueryType kCompactedSizeQuery = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
// The frames compactSettled waits for the compacted sizes a settle's last frame asked for, once that frame
// is done (they are in by then: this only guards against a query never written), before it gives up
// compacting and lets the scratch go
constexpr uint32_t kCompactTries = 8;
// GpuScene::m_blasOf's bit for a settling set's BLAS (of its Settle's), the set's index below it
constexpr uint32_t kSettleBit = 1u << 31;
// A matrix's floats, as a collider's placement is compared
constexpr size_t kMatrixFloats = sizeof(glm::mat4) / sizeof(float);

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
constexpr size_t                  kSettleTables    = 15;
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
                                             settle.shift.size() * sizeof(glm::vec2),
                                             settle.live.size() * sizeof(uint32_t)};
  for(size_t& b : bytes)
    b = std::max(b, kLeastTableBytes);
  return bytes;
}

VkDeviceSize alignUp(VkDeviceSize bytes, VkDeviceSize alignment) {
  return (bytes + alignment - 1) / alignment * alignment;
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


namespace {
// An image of a material's on the GPU, shared by the texture sets that hold it
struct TextureImage {
  TextureImage()                               = default;
  TextureImage(const TextureImage&)            = delete;
  TextureImage& operator=(const TextureImage&) = delete;
  ~TextureImage() {
    if(alloc)
      alloc->destroyImage(image);
  }
  nvvk::ResourceAllocator* alloc = nullptr;
  nvvk::Image              image;
  uint64_t                 bytes  = 0;  // its levels', as uploaded
  uint64_t                 memory = 0;  // the GPU memory it holds
};
}  // namespace

struct GpuScene::Textures {
  explicit Textures(VkDevice device)
      : device(device) {}
  Textures(const Textures&)            = delete;
  Textures& operator=(const Textures&) = delete;
  ~Textures() {
    images.clear();                                  // each freed with the last set that holds it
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
  /// The image of the scene's `image` it holds, if it holds it
  std::shared_ptr<TextureImage> imageOf(const std::shared_ptr<const scene::Image>& image) const {
    const auto found = slotOf.find(image);
    return found == slotOf.end() || found->second == shaderio::kNoTexture ? nullptr : images[size_t(found->second)];
  }

  VkDevice                                   device = VK_NULL_HANDLE;
  std::vector<std::shared_ptr<TextureImage>> images;  // one a slot
  VkSampler                                  sampler = VK_NULL_HANDLE;
  VkDescriptorSetLayout                      layout  = VK_NULL_HANDLE;
  VkDescriptorPool                           pool    = VK_NULL_HANDLE;
  VkDescriptorSet                            set     = VK_NULL_HANDLE;
  uint64_t                                   bytes   = 0;  // their levels', as uploaded
  uint64_t                                   memory  = 0;  // the GPU memory their images hold
  // each image of the scene they were made for, and its slot (kNoTexture for one left out): by its
  // owner, so an image freed since is never taken for another made where it was
  std::map<std::weak_ptr<const scene::Image>, int32_t, std::owner_less<>> slotOf;
};

struct GpuScene::Geometry {
  Geometry()                           = default;
  Geometry(const Geometry&)            = delete;
  Geometry& operator=(const Geometry&) = delete;
  ~Geometry() {
    if(alloc)
      alloc->destroyBuffer(buffer);
  }
  /// The triangles of a part that indexes it: its indices (the object, by its owner), and where they are
  struct Triangles {
    std::weak_ptr<const std::vector<uint32_t>> source;
    const void*                                key    = nullptr;
    VkDeviceSize                               offset = 0;
    uint32_t                                   count  = 0;  ///< indices
  };
  /// What doesn't move as a set is posed, a buffer of its own: its texture coordinates and the triangles
  /// that index it, which a set of the same shape posed again shares (a figure's hair, its every step)
  struct Still {
    Still()                        = default;
    Still(const Still&)            = delete;
    Still& operator=(const Still&) = delete;
    ~Still() {
      if(alloc)
        alloc->destroyBuffer(buffer);
    }
    nvvk::ResourceAllocator* alloc = nullptr;
    nvvk::Buffer             buffer;
    VkDeviceSize             bytes        = 0;
    VkDeviceSize             texCoordsAt  = 0;
    bool                     hasTexCoords = false;
    uint32_t                 vertexCount  = 0;
    std::vector<Triangles>   lists;
    std::weak_ptr<const scene::Vertices> texCoordsOf;  // the newest set of the texture coordinates it holds (build thread)
  };
  /// Whether it is `set`'s: the same object, alive
  bool isOf(const std::shared_ptr<const scene::Vertices>& set) const { return key == set.get() && !source.expired(); }
  /// Its triangles of `indices`, if it holds them
  std::optional<uint32_t> listOf(const std::shared_ptr<const std::vector<uint32_t>>& indices) const {
    for(uint32_t l = 0; l < still->lists.size(); ++l)
      if(still->lists[l].key == indices.get() && !still->lists[l].source.expired())
        return l;
    return std::nullopt;
  }
  VkDeviceAddress positions() const { return buffer.address; }
  VkDeviceAddress normals() const { return hasNormals ? buffer.address + normalsAt : 0; }
  VkDeviceAddress texCoords() const { return still->hasTexCoords ? still->buffer.address + still->texCoordsAt : 0; }
  VkDeviceAddress tangents() const { return hasTangents ? buffer.address + tangentsAt : 0; }
  VkDeviceAddress colors() const { return hasColors ? buffer.address + colorsAt : 0; }
  VkDeviceAddress indices(uint32_t list) const { return still->buffer.address + still->lists[list].offset; }

  nvvk::ResourceAllocator*             alloc = nullptr;
  std::weak_ptr<const scene::Vertices> source;
  const scene::Vertices*               key = nullptr;
  nvvk::Buffer                         buffer;  // what moves: its positions, normals and tangents, and its colours
  VkDeviceSize                         bytes       = 0;
  uint32_t                             vertexCount = 0;
  VkDeviceSize                         normalsAt = 0, tangentsAt = 0, colorsAt = 0;
  bool                                 hasNormals = false, hasTangents = false, hasColors = false;
  std::shared_ptr<Still>               still;
  bool                                 newStill = false;  // made for it, not shared: uploaded with it
};

struct GpuScene::Blas {
  Blas()                       = default;
  Blas(const Blas&)            = delete;
  Blas& operator=(const Blas&) = delete;
  ~Blas() {
    if(alloc)
      alloc->destroyAcceleration(accel);
  }
  /// One of its geometries: a geometry's triangles, as a ray stops at them or not
  struct Part {
    const Geometry* geometry                       = nullptr;
    uint32_t        list                           = 0;
    bool            opaque                         = false;
    auto            operator<=>(const Part&) const = default;
  };
  /// What a refit of it needs the same: each part's triangles (their indices' object), vertex count and opacity
  struct Shape {
    const void* indices                         = nullptr;
    uint32_t    vertexCount                     = 0;
    bool        opaque                          = false;
    auto        operator<=>(const Shape&) const = default;
  };
  std::vector<Shape> topology() const {
    std::vector<Shape> out;
    for(const Part& part : content)
      out.push_back({part.geometry->still->lists[part.list].key, part.geometry->vertexCount, part.opaque});
    return out;
  }

  nvvk::ResourceAllocator*                     alloc = nullptr;
  nvvk::AccelerationStructure                  accel;
  std::vector<Part>                            content;
  std::vector<std::shared_ptr<const Geometry>> geometries;  // what it reads, held while it lives
  uint32_t                                     prop = 0;
  bool                   refittable = false;  // built with kRefittableBuildFlags: a refit may start from it
  bool                   compacted  = true;   // as small as it gets: a polish leaves it
  std::vector<glm::vec3> shape;               // a sample of its vertices as built (movedFar)
};

struct GpuScene::Settle {
  Settle()                         = default;
  Settle(const Settle&)            = delete;
  Settle& operator=(const Settle&) = delete;
  ~Settle() {
    if(!alloc)
      return;
    for(SetBlas& blas : blases) {
      alloc->destroyAcceleration(blas.accel);
      alloc->destroyAcceleration(blas.liveAccel);
    }
    for(nvvk::Buffer* buffer : tables())
      alloc->destroyBuffer(*buffer);
    if(queries)
      vkDestroyQueryPool(device, queries, nullptr);
  }
  std::array<nvvk::Buffer*, kSettleTables> tables() {
    return {&chains,   &dynamics,      &position,   &previous,  &initial,   &rest,  &cageOf, &cage,
            &restCage, &ribbonStrands, &ribbonSets, &pointCage, &halfWidth, &shift, &live};
  }
  /// A settling set's BLAS, built again where it is once settled, and its build
  struct SetBlas {
    nvvk::AccelerationStructure          accel;
    nvvk::AccelerationStructureBuildData build{.asType = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR};
    VkDeviceSize                         builtSize = 0;      // as built: what a build into it needs
    bool                                 compacted = false;  // smaller than that: a build goes into another
    // its live hair's: over the head of each part's triangles (render::liveTriangles), built again every
    // frame the hair moves; none where its share has no triangles. Made by the render thread as a live
    // settle starts (makeLiveHair) and let go as it ends (recordSettleBuild): none while no hair moves.
    nvvk::AccelerationStructure          liveAccel;
    nvvk::AccelerationStructureBuildData liveBuild{.asType = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR};
    bool                                 hasLive = false;
  };

  nvvk::ResourceAllocator* alloc  = nullptr;
  VkDevice                 device = VK_NULL_HANDLE;
  // what it is of: each settling set's geometry (its ribbons are drawn into its buffer) and strands, and
  // its BLAS's parts as a ray stops at them or not (the builds' geometry flags)
  std::vector<std::shared_ptr<const Geometry>>       geometries;
  std::vector<std::shared_ptr<const scene::Strands>> strands;
  std::vector<std::vector<GpuScene::Blas::Part>>     contents;
  nvvk::Buffer chains, dynamics, position, previous, initial, rest, cageOf, cage, restCage, ribbonStrands, ribbonSets,
      pointCage, halfWidth, shift, live;
  std::vector<SettleTables::Live>            setLive;  // each set's live strands, of `live`, and their share of it
  uint32_t                                   chainCount = 0;
  std::vector<std::pair<uint32_t, uint32_t>> setStrands;           // each set's first strand and how many
  std::vector<SetBlas>                       blases;               // one a set
  VkDeviceSize                               scratchSize     = 0;  // a build of the largest of them
  VkDeviceSize                               liveScratchSize = 0;  // and of the largest live one
  VkQueryPool                                queries         = VK_NULL_HANDLE;
  bool                                       queried         = false;  // their compacted sizes asked for since built
  uint32_t                                   compactTries    = 0;      // frames compactSettled found them not in
  // the render thread's once it is drawn: its BLASes built over its ribbons (settleBuilt), and those
  // ribbons as styled rather than as it settled (drawnStyled)
  bool built       = false;
  bool drawnStyled = true;
  // the render thread's: the TLAS's rows stand on the sets' live BLASes (its hair is moving), not their own
  bool drawnLive = false;
  // the render thread's word, which the build thread reads: settled (or put back) as far as it goes; its
  // BLASes compacted (a build into them needs others of their full size); their bytes, the live ones' too
  std::atomic<bool>     settled{false};
  std::atomic<bool>     compacted{false};
  std::atomic<uint64_t> blasBytes{0};
  /// Their bytes now, into blasBytes: by the build thread before any frame draws it, the render thread's after
  void countBlases() {
    uint64_t bytes = 0;
    for(const SetBlas& blas : blases)
      bytes += blas.accel.buffer.bufferSize + blas.liveAccel.buffer.bufferSize;
    blasBytes = bytes;
  }
};

struct GpuScene::Measures {
  /// An image's measure, by its owner (so one freed since is never taken for another made where it was)
  template <class T>
  using ByImage = std::map<std::weak_ptr<const scene::Image>, T, std::owner_less<>>;
  ByImage<float>     slopes;  // normalSlopeVariance's
  ByImage<glm::vec3> means;   // imageMean's
  /// Forgets the images freed since, once they are many
  void prune() {
    constexpr size_t kPruneAt = 4096;  // measures kept before those of images gone are let go
    if(slopes.size() + means.size() < kPruneAt)
      return;
    std::erase_if(slopes, [](const auto& entry) { return entry.first.expired(); });
    std::erase_if(means, [](const auto& entry) { return entry.first.expired(); });
  }
};

struct GpuScene::Hidden {
  std::vector<std::shared_ptr<Geometry>> geometries;
  std::vector<std::shared_ptr<Blas>>     blases;
  /// each image by its scene's (by its owner: one freed since is never taken for another made where it was)
  std::map<std::weak_ptr<const scene::Image>, std::shared_ptr<TextureImage>, std::owner_less<>> images;
};

/// What a version replaced on the render thread, freed once the frames that may read it are done
struct GpuScene::Replaced {
  Replaced()                           = default;
  Replaced(const Replaced&)            = delete;
  Replaced& operator=(const Replaced&) = delete;
  ~Replaced() {
    for(nvvk::AccelerationStructure& accel : accels)
      alloc->destroyAcceleration(accel);
    for(nvvk::Buffer& buffer : buffers)
      alloc->destroyBuffer(buffer);
  }
  nvvk::ResourceAllocator*                 alloc = nullptr;
  std::vector<nvvk::AccelerationStructure> accels;
  std::vector<nvvk::Buffer>                buffers;
};

struct GpuScene::Pending {
  const scene::RenderScene*       scene = nullptr;
  std::shared_ptr<const GpuScene> drawn;  // held until built: what it shares, and the BLASes it refits
  bool                            polish = false;
  // the textures: a version before's whole, or a set of its own of images shared and new
  std::shared_ptr<const Textures>            reuse;
  std::vector<int32_t>                       slots;       // where each of the scene's images is in the set
  std::vector<std::shared_ptr<TextureImage>> slotImages;  // the new set's, one a slot: those shared, none for a new one
  std::vector<size_t>                        slotSource;  // each slot's image of the scene
  std::vector<uint32_t>                      newSlots;    // the slots of images made anew
  // the geometries: each of the scene's vertex sets' (of m_geometries), each part's triangles in it
  std::vector<uint32_t> geometryOf, listOf;
  struct NewGeometry {
    uint32_t              geometry = 0;  // of m_geometries
    uint32_t              set      = 0;  // of the scene's vertex sets
    std::vector<uint32_t> lists;         // the scene's parts whose triangles it holds, in its lists' order
  };
  std::vector<NewGeometry> newGeometries;
  // the BLASes made, each a layout BLAS's (of m_blases), as compacted, refittable or a refit of another
  using Make = BlasMake;
  struct NewBlas {
    uint32_t                             blas = 0;
    Make                                 make = Make::Compacted;
    nvvk::AccelerationStructureBuildData build{.asType = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR};
    std::vector<uint32_t>                parts;  // the layout's parts it is built over, one a geometry
    std::shared_ptr<const Blas>          from;   // a refit's: what it is refitted from
  };
  std::vector<NewBlas> newBlases;
  // a settle of its own: its tables, and its BLASes' builds (their parts); built by the first frame that
  // draws it where it shares a set's vertices with a version before (Settle::built)
  bool                               newSettle     = false;
  bool                               settleByFrame = false;
  SettleTables                       settle;
  std::vector<std::vector<uint32_t>> settleParts;  // each settling set's layout parts
  // the tables, kept until they are copied in
  std::vector<shaderio::GpuPart>     parts;
  std::vector<shaderio::GpuMaterial> materials;
  SceneLights                        lights;
  PackedWater                        water;  // the skin's water, packed (RenderScene::water)
  VkDeviceSize                       scratchAlignment = 0;
  VkDeviceSize                       batchScratchSize = 0;  // a batch of the compacted BLASes' builds'
  VkDeviceSize                       buildScratchSize = 0;  // the refittable builds' and the refits', one at a time
  VkDeviceSize                       tlasScratchSize  = 0;
  bool                               settleScratch    = false;  // it settles, or may, and needs scratch for it
  MemoryNeed                         need;
  std::shared_ptr<const Hidden>      hidden;  // what the props hidden keep once it is made
};

std::string GpuScene::Stats::update() const {
  if(!incremental)
    return {};
  return std::format("{} of {} vertex sets uploaded ({:.1f} MB); BLASes {} built, {} refitted, {} kept; {} new textures; {} hidden sets kept",
                     newGeometries, geometries, double(uploadedBytes) / kBytesPerMb, builtBlases, refitBlases,
                     keptBlases, newTextures, hiddenKept);
}

GpuScene::GpuScene() = default;

GpuScene::~GpuScene() {
  destroy();
}

WaterAddresses GpuScene::water() const {
  if(m_water.address == 0)
    return {};
  return {.grids = m_water.address,
          .cells = m_water.address + m_waterLayout.cells,
          .refs  = m_water.address + m_waterLayout.refs,
          .items = m_water.address + m_waterLayout.items,
          .count = m_waterLayout.grids};
}

void GpuScene::destroy() {
  if(m_alloc) {
    m_alloc->destroyAcceleration(m_tlas);
    for(nvvk::Buffer* buffer : buffers())
      m_alloc->destroyBuffer(*buffer);
    m_alloc->destroyBuffer(m_settleScratch);
  }
  m_settleScratch      = {};
  m_settleScratchBytes = 0;
  m_geometries.clear();  // each freed with the last version that holds it
  m_blases.clear();
  m_blasOf.clear();
  m_settle.reset();
  m_measures.reset();
  m_textures.reset();
  m_replaced.reset();
  m_layout       = {};
  m_lightCount   = 0;
  m_emitterCount = 0;
  m_waterLayout  = {};
  m_lamps.clear();
  m_tlasBuild = {.asType = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR};
  m_tlasBuilt = false;
  m_device    = VK_NULL_HANDLE;
  m_pending.reset();
  m_hitOwners = {};
  m_tlas      = {};
  m_stats     = {};
  m_change    = {};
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
  std::set<const void*> seen;
  uint64_t              bytes = 0;
  countMemory(seen, bytes);
  return bytes - textureMemoryBytes();
}

void GpuScene::countMemory(std::set<const void*>& seen, uint64_t& bytes) const {
  bytes += m_tlas.buffer.bufferSize + m_settleScratchBytes.load();
  for(const nvvk::Buffer* buffer : buffers())
    bytes += buffer->bufferSize;
  for(const std::shared_ptr<Geometry>& geometry : m_geometries) {
    if(seen.insert(geometry.get()).second)
      bytes += geometry->buffer.bufferSize;
    if(seen.insert(geometry->still.get()).second)
      bytes += geometry->still->buffer.bufferSize;
  }
  for(const std::shared_ptr<Blas>& blas : m_blases)
    if(seen.insert(blas.get()).second)
      bytes += blas->accel.buffer.bufferSize;
  if(m_settle && seen.insert(m_settle.get()).second) {
    for(nvvk::Buffer* table : m_settle->tables())
      bytes += table->bufferSize;
    bytes += m_settle->blasBytes.load();
  }
  if(m_textures)
    countTextureMemory(*m_textures, seen, bytes);
}

void GpuScene::countTextureMemory(const Textures& textures, std::set<const void*>& seen, uint64_t& bytes) {
  for(const std::shared_ptr<TextureImage>& image : textures.images)
    if(image && seen.insert(image.get()).second)
      bytes += image->memory;
}

void GpuScene::countHiddenMemory(const Hidden& hidden, std::set<const void*>& seen, uint64_t& bytes) {
  for(const std::shared_ptr<Geometry>& geometry : hidden.geometries) {
    if(seen.insert(geometry.get()).second)
      bytes += geometry->buffer.bufferSize;
    if(seen.insert(geometry->still.get()).second)
      bytes += geometry->still->buffer.bufferSize;
  }
  for(const std::shared_ptr<Blas>& blas : hidden.blases)
    if(seen.insert(blas.get()).second)
      bytes += blas->accel.buffer.bufferSize;
  for(const auto& [source, image] : hidden.images)
    if(seen.insert(image.get()).second)
      bytes += image->memory;
}

void GpuScene::markShared(std::set<const void*>& seen) const {
  for(const std::shared_ptr<Geometry>& geometry : m_geometries) {
    seen.insert(geometry.get());
    seen.insert(geometry->still.get());
  }
  for(const std::shared_ptr<Blas>& blas : m_blases)
    seen.insert(blas.get());
  if(m_settle)
    seen.insert(m_settle.get());
  // its images: its set's once made, else the set it takes whole or those it shares into one of its own
  const auto markImages = [&](std::span<const std::shared_ptr<TextureImage>> images) {
    for(const std::shared_ptr<TextureImage>& image : images)
      if(image)
        seen.insert(image.get());
  };
  if(m_textures)
    markImages(m_textures->images);
  else if(m_pending && m_pending->reuse)
    markImages(m_pending->reuse->images);
  else if(m_pending)
    markImages(m_pending->slotImages);
}

const MemoryNeed& GpuScene::need() const {
  static const MemoryNeed kNone;
  return m_pending ? m_pending->need : kNone;
}

bool GpuScene::takesTextures() const {
  return m_pending && m_pending->reuse;
}

std::shared_ptr<const GpuScene::Hidden> GpuScene::keptHidden() const {
  return m_pending ? m_pending->hidden : nullptr;
}

std::shared_ptr<const GpuScene::Hidden> GpuScene::keepHidden(const scene::RenderScene& scene, const GpuScene* drawn, const Hidden* before) {
  return hiddenOf(scene, drawn, before, nullptr);
}

std::shared_ptr<const GpuScene::Hidden> GpuScene::hiddenOf(const scene::RenderScene& scene,
                                                           const GpuScene*           drawn,
                                                           const Hidden*             before,
                                                           const GpuScene*           made) {
  if(scene.hidden.vertices.empty() && scene.hidden.images.empty())
    return nullptr;
  std::set<const void*> hiddenSets, hiddenImages, used;  // what the props hidden drew; what `made` holds itself
  for(const std::shared_ptr<const scene::Vertices>& set : scene.hidden.vertices)
    hiddenSets.insert(set.get());
  for(const std::shared_ptr<const scene::Image>& image : scene.hidden.images)
    hiddenImages.insert(image.get());
  if(made)
    made->markShared(used);
  auto out = std::make_shared<Hidden>();
  // each vertex set a prop hidden drew, as long as it lives (its prop's flatten, kept for when it shows again)
  std::set<const void*> kept;
  const auto            keepGeometry = [&](const std::shared_ptr<Geometry>& geometry) {
    if(hiddenSets.contains(geometry->key) && !geometry->source.expired() && !used.contains(geometry.get())
       && kept.insert(geometry.get()).second)
      out->geometries.push_back(geometry);
  };
  // a BLAS over those alone
  const auto keepBlas = [&](const std::shared_ptr<Blas>& blas) {
    if(!used.contains(blas.get()) && !kept.contains(blas.get()) && !blas->geometries.empty()
       && std::ranges::all_of(blas->geometries,
                              [&](const std::shared_ptr<const Geometry>& g) { return kept.contains(g.get()); })) {
      kept.insert(blas.get());
      out->blases.push_back(blas);
    }
  };
  const auto keepImage = [&](const std::weak_ptr<const scene::Image>& source, const std::shared_ptr<TextureImage>& image) {
    const std::shared_ptr<const scene::Image> alive = source.lock();
    if(alive && image && hiddenImages.contains(alive.get()) && !used.contains(image.get()))
      out->images.emplace(source, image);
  };
  if(drawn)
    for(const std::shared_ptr<Geometry>& geometry : drawn->m_geometries)
      keepGeometry(geometry);
  if(before)
    for(const std::shared_ptr<Geometry>& geometry : before->geometries)
      keepGeometry(geometry);
  if(drawn)
    for(const std::shared_ptr<Blas>& blas : drawn->m_blases)
      keepBlas(blas);
  if(before)
    for(const std::shared_ptr<Blas>& blas : before->blases)
      keepBlas(blas);
  if(drawn && drawn->m_textures)
    for(const auto& [source, slot] : drawn->m_textures->slotOf)
      if(slot != shaderio::kNoTexture)
        keepImage(source, drawn->m_textures->images[size_t(slot)]);
  if(before)
    for(const auto& [source, image] : before->images)
      keepImage(source, image);
  if(out->geometries.empty() && out->images.empty())
    return nullptr;
  return out;
}

bool GpuScene::polishable() const {
  return std::ranges::any_of(m_blases,
                             [](const std::shared_ptr<Blas>& blas) { return blas->refittable && !blas->compacted; });
}

bool GpuScene::settled() const {
  return m_settle && m_settle->settled.load();
}

bool GpuScene::settleBuilt() const {
  return m_settle && m_settle->built;
}

bool GpuScene::drawnStyled() const {
  return m_settle && m_settle->drawnStyled;
}

void GpuScene::setDrawnStyled(bool styled) {
  if(m_settle)
    m_settle->drawnStyled = styled;
}

void GpuScene::setSettleScratch(nvvk::Buffer scratch) {
  m_settleScratch      = scratch;
  m_settleScratchBytes = scratch.bufferSize;
}

void GpuScene::setSettled(bool done) {
  if(!m_settle)
    return;
  m_settle->settled = done;
  if(!done)
    m_settle->queried = false;  // to be built again: what was asked of its last build is of no use
}

std::shared_ptr<void> GpuScene::takeReplaced() {
  return std::exchange(m_replaced, nullptr);
}

void GpuScene::takeSettleScratch(GpuScene& before) {
  if(m_settle && m_settle == before.m_settle && !m_settleScratch.buffer && before.m_settleScratch.buffer) {
    setSettleScratch(before.m_settleScratch);
    before.setSettleScratch({});
  }
}

std::string GpuScene::plan(const Device&                   device,
                           const scene::RenderScene&       scene,
                           std::shared_ptr<const GpuScene> drawn,
                           std::shared_ptr<const Textures> reuse,
                           bool                            polish,
                           std::shared_ptr<const Hidden>   hidden) {
  destroy();
  m_world = scene.world;  // the planet it stands on, for the frames that draw it
  if(drawn && drawn->empty())
    drawn.reset();
  // the vertex sets the version drawn has, and those the props hidden kept, by their objects: checked when
  // they were made
  std::map<const scene::Vertices*, std::shared_ptr<Geometry>> drawnGeometries;
  if(drawn)
    for(const std::shared_ptr<Geometry>& geometry : drawn->m_geometries)
      drawnGeometries.emplace(geometry->key, geometry);
  if(hidden)
    for(const std::shared_ptr<Geometry>& geometry : hidden->geometries)
      drawnGeometries.emplace(geometry->key, geometry);
  const auto drawnGeometryOf = [&](size_t set) -> std::shared_ptr<Geometry> {
    const std::shared_ptr<const scene::Vertices> item  = scene.vertices.item(set);
    const auto                                   found = drawnGeometries.find(item.get());
    return found != drawnGeometries.end() && found->second->isOf(item) ? found->second : nullptr;
  };
  // the parts that index each set: a set the version drawn has with every one of their triangles was
  // checked as it was made, and isn't gone over again
  std::vector<std::vector<uint32_t>> partsOf(scene.vertices.size());
  for(uint32_t p = 0; p < scene.parts.size(); ++p)
    if(scene.parts[p].vertices < scene.vertices.size())
      partsOf[scene.parts[p].vertices].push_back(p);
  const auto drawnWhole = [&](size_t set) {
    const std::shared_ptr<Geometry> geometry = drawnGeometryOf(set);
    return geometry && std::ranges::all_of(partsOf[set], [&](uint32_t p) {
             return geometry->listOf(scene.parts[p].indices.shared()).has_value();
           });
  };
  if(std::string problem = scene.firstProblem(drawnWhole); !problem.empty())
    return problem;
  if(scene.images.size() > kMaxTextures)
    return std::format("it has {} textures, past the {} a scene may have", scene.images.size(), kMaxTextures);
  m_pending              = std::make_unique<Pending>();
  Pending&       pending = *m_pending;
  MemoryNeed&    need    = pending.need;
  const VkDevice dev     = device.context().getDevice();
  m_device               = dev;
  pending.scene          = &scene;
  pending.drawn          = drawn;
  pending.polish         = polish;
  m_stats.incremental    = drawn != nullptr || hidden != nullptr;
  auto fail              = [&](std::string why) {
    destroy();
    return why;
  };

  // The images the GPU can read, each a slot in the textures' set; the rest are left out, their
  // materials read without them. A version before's set whole, where it holds every one of these (an
  // edit's: moving props leaves their images as they were); else a set of its own, each image a version
  // before holds (or a prop hidden kept) shared with it, only those it hasn't uploaded
  std::vector<int32_t>& slots = pending.slots;
  slots.assign(scene.images.size(), shaderio::kNoTexture);
  const std::shared_ptr<const Textures> drawnTextures = drawn ? drawn->m_textures : nullptr;
  for(const std::shared_ptr<const Textures>& whole : {drawnTextures, reuse})
    if(std::optional<std::vector<int32_t>> reused = whole ? whole->slotsOf(scene) : std::nullopt; reused && !pending.reuse) {
      slots         = std::move(*reused);
      pending.reuse = whole;
    }
  for(size_t i = 0; i < scene.images.size() && !pending.reuse; ++i) {
    // one a set before held, or left out (its format the GPU can't sample): as it was there
    std::shared_ptr<TextureImage> held;
    bool                          leftOut = false;
    for(const std::shared_ptr<const Textures>& before : {drawnTextures, reuse})
      if(before && !held && !leftOut) {
        const auto found = before->slotOf.find(scene.images[i]);
        if(found != before->slotOf.end()) {
          leftOut = found->second == shaderio::kNoTexture;
          held    = leftOut ? nullptr : before->images[size_t(found->second)];
        }
      }
    if(leftOut)
      continue;
    if(!held && hidden)
      if(const auto found = hidden->images.find(scene.images[i]); found != hidden->images.end())
        held = found->second;
    if(!held) {
      const auto         format = VkFormat(scene.images[i]->format);
      VkFormatProperties properties{};
      vkGetPhysicalDeviceFormatProperties(device.context().getPhysicalDevice(), format, &properties);
      if((properties.optimalTilingFeatures & kImageFeatures) != kImageFeatures) {
        LOGW("GPU scene: texture %zu is in %s, which this GPU can't sample: its materials read without it\n", i,
             string_VkFormat(format));
        continue;
      }
    }
    slots[i] = int32_t(pending.slotImages.size());
    if(!held)
      pending.newSlots.push_back(uint32_t(pending.slotImages.size()));
    pending.slotImages.push_back(std::move(held));
    pending.slotSource.push_back(i);
  }
  for(const uint32_t slot : pending.newSlots) {
    const size_t        i      = pending.slotSource[slot];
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
  m_stats.newTextures = uint32_t(pending.newSlots.size());

  // The vertex sets on the GPU, each with the triangles of every part that indexes it: the version
  // drawn's where it has the set (the same object) and those triangles, else a buffer of its own. Props
  // of one model share their sets' objects, and so a buffer.
  pending.geometryOf.assign(scene.vertices.size(), 0);
  pending.listOf.assign(scene.parts.size(), 0);
  // the version drawn's geometries by their first triangles: a set made again of the same shape shares
  // what doesn't move of one of them
  std::map<const void*, std::vector<std::shared_ptr<Geometry>>> drawnByTriangles;
  for(const auto& [key, geometry] : drawnGeometries)
    if(!geometry->still->lists.empty())
      drawnByTriangles[geometry->still->lists[0].key].push_back(geometry);
  std::map<const scene::Vertices*, std::vector<uint32_t>> setsOf;   // each object's sets of the scene
  std::vector<const scene::Vertices*>                     objects;  // in the order first met
  for(uint32_t v = 0; v < scene.vertices.size(); ++v)
    if(!partsOf[v].empty()) {
      auto [at, added] = setsOf.try_emplace(scene.vertices.item(v).get());
      if(added)
        objects.push_back(at->first);
      at->second.push_back(v);
    }
  for(const scene::Vertices* object : objects) {
    const std::vector<uint32_t>& sets = setsOf[object];
    // the triangles that index it, each object once, in the order first met; a part of each
    std::vector<uint32_t> lists;
    for(const uint32_t v : sets)
      for(const uint32_t p : partsOf[v])
        if(std::ranges::none_of(lists, [&](uint32_t q) { return scene.parts[q].indices.shares(scene.parts[p].indices); }))
          lists.push_back(p);
    std::shared_ptr<Geometry> geometry = drawnGeometryOf(sets[0]);
    if(geometry
       && std::ranges::any_of(lists, [&](uint32_t p) { return !geometry->listOf(scene.parts[p].indices.shared()); }))
      geometry.reset();  // its sets' parts index it otherwise now
    const auto at = uint32_t(m_geometries.size());
    if(!geometry) {
      // a buffer of its own of what moves: its positions, normals and tangents
      const std::shared_ptr<const scene::Vertices> item = scene.vertices.item(sets[0]);
      const scene::Vertices&                       set  = *item;
      geometry                                          = std::make_shared<Geometry>();
      geometry->source                                  = item;
      geometry->key                                     = object;
      geometry->vertexCount                             = uint32_t(set.positions.size());
      VkDeviceSize end                                  = set.positions.size() * sizeof(glm::vec3);
      const auto   section = [&](size_t count, size_t elementBytes, VkDeviceSize& at, bool& has) {
        has = count > 0;
        if(!has)
          return;
        at  = alignUp(end, kSectionAlignment);
        end = at + count * elementBytes;
      };
      section(set.normals.size(), sizeof(glm::vec3), geometry->normalsAt, geometry->hasNormals);
      section(set.tangents.size(), sizeof(glm::vec4), geometry->tangentsAt, geometry->hasTangents);
      section(set.colors.size(), sizeof(uint32_t), geometry->colorsAt, geometry->hasColors);
      geometry->bytes = end;
      need.buffers += end;
      m_stats.uploadedBytes += end;
      // what doesn't move: a drawn geometry's of the same shape (its triangles, the same objects; its texture
      // coordinates, the same numbers), else its own
      const auto stillFits = [&](const Geometry& before) {
        const Geometry::Still& still = *before.still;
        if(still.vertexCount != geometry->vertexCount || still.hasTexCoords != !set.texCoords.empty()
           || std::ranges::any_of(lists, [&](uint32_t p) { return !before.listOf(scene.parts[p].indices.shared()); }))
          return false;
        const std::shared_ptr<const scene::Vertices> was = still.texCoordsOf.lock();
        return was && (was.get() == item.get() || was->texCoords == set.texCoords);
      };
      if(const auto found = drawnByTriangles.find(scene.parts[lists[0]].indices.shared().get());
         found != drawnByTriangles.end())
        for(const std::shared_ptr<Geometry>& before : found->second)
          if(!geometry->still && stillFits(*before)) {
            geometry->still = before->still;
            // the newest set of those texture coordinates, as the one it was made of may go (the build
            // thread's alone: the frames never read it)
            geometry->still->texCoordsOf = item;
          }
      if(!geometry->still) {
        auto still            = std::make_shared<Geometry::Still>();
        still->vertexCount    = geometry->vertexCount;
        still->texCoordsOf    = item;
        still->hasTexCoords   = !set.texCoords.empty();
        VkDeviceSize stillEnd = set.texCoords.size() * sizeof(glm::vec2);
        for(const uint32_t p : lists) {
          const scene::Part& part   = scene.parts[p];
          const VkDeviceSize offset = alignUp(stillEnd, kSectionAlignment);
          still->lists.push_back({.source = part.indices.shared(),
                                  .key    = part.indices.shared().get(),
                                  .offset = offset,
                                  .count  = uint32_t(part.indices.size())});
          stillEnd = offset + part.indices.size() * sizeof(uint32_t);
        }
        still->bytes       = stillEnd;
        geometry->still    = std::move(still);
        geometry->newStill = true;
        need.buffers += stillEnd;
        m_stats.uploadedBytes += stillEnd;
      }
      pending.newGeometries.push_back({.geometry = at, .set = sets[0], .lists = lists});
    }
    for(const uint32_t v : sets) {
      pending.geometryOf[v] = at;
      for(const uint32_t p : partsOf[v])
        pending.listOf[p] = *geometry->listOf(scene.parts[p].indices.shared());
    }
    m_geometries.push_back(std::move(geometry));
  }
  m_stats.geometries    = uint32_t(m_geometries.size());
  m_stats.newGeometries = uint32_t(pending.newGeometries.size());

  VkPhysicalDeviceAccelerationStructurePropertiesKHR asProperties{
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
  VkPhysicalDeviceProperties2 properties{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &asProperties};
  vkGetPhysicalDeviceProperties2(device.context().getPhysicalDevice(), &properties);
  pending.scratchAlignment = asProperties.minAccelerationStructureScratchOffsetAlignment;
  m_scratchAlignment       = pending.scratchAlignment;
  const auto aligned       = [&](VkDeviceSize bytes) { return alignUp(bytes, pending.scratchAlignment); };

  // A BLAS's geometry, each part one of its triangles' lists: its build's input, the buffers' addresses
  // put in by create() (they aren't made yet)
  m_layout                 = layOutBlases(scene);
  const BlasLayout& layout = m_layout;
  const auto        partOf = [&](uint32_t p) -> Blas::Part {
    return {.geometry = m_geometries[pending.geometryOf[scene.parts[p].vertices]].get(),
            .list     = pending.listOf[p],
            .opaque   = stopsEveryRay(scene.materials[scene.parts[p].material], scene, slots)};
  };
  // `counts`: each part's triangles built over, from its first (a live hair's share); none: all of them
  const auto buildOf = [&](const std::vector<uint32_t>& parts, VkBuildAccelerationStructureFlagsKHR flags,
                           const std::vector<uint32_t>* counts = nullptr) {
    nvvk::AccelerationStructureBuildData build{.asType = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR};
    for(size_t g = 0; g < parts.size(); ++g) {
      const uint32_t   p    = parts[g];
      const Blas::Part part = partOf(p);
      // a part a ray may go through gives the ray queries its hits to test (path_trace.slang's alpha
      // tests), each once: a test drawn twice would keep it twice as often
      VkAccelerationStructureGeometryKHR geometry{
          .sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
          .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
          .flags = VkGeometryFlagsKHR(part.opaque ? VK_GEOMETRY_OPAQUE_BIT_KHR : VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR),
      };
      geometry.geometry.triangles = {
          .sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
          .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
          .vertexStride = sizeof(glm::vec3),
          .maxVertex    = part.geometry->vertexCount - 1,
          .indexType    = VK_INDEX_TYPE_UINT32,
      };
      build.addGeometry(geometry, {.primitiveCount = counts ? (*counts)[g] : uint32_t(scene.parts[p].triangleCount())});
    }
    const VkAccelerationStructureBuildSizesInfoKHR sizes = build.finalizeGeometry(dev, flags);
    return std::pair(std::move(build), sizes);
  };
  // the prop each layout BLAS draws: its parts' (a part is a prop's alone)
  std::vector<uint32_t> propOfPart(scene.parts.size(), 0);
  for(const scene::Placement& placement : scene.placements)
    propOfPart[placement.part] = placement.prop;

  // Settling strand hair: the version drawn's where it is of the same sets and strands, each set's BLAS of
  // the same parts as a ray stops at them (and so as far as it settled), else tables of its own
  std::vector<int32_t> settleOf(layout.blases.size(), -1);  // each layout BLAS's settling set, -1 for none
  if(!scene.settling.empty()) {
    for(size_t b = 0; b < layout.blases.size(); ++b)
      if(layout.blases[b].settles)
        for(size_t s = 0; s < scene.settling.size(); ++s)
          if(scene.parts[layout.blases[b].parts[0]].vertices == scene.settling[s].vertices)
            settleOf[b] = int32_t(s);
    std::vector<std::shared_ptr<const Geometry>>       geometries;
    std::vector<std::shared_ptr<const scene::Strands>> strands;
    std::vector<std::vector<Blas::Part>>               contents(scene.settling.size());
    for(const scene::SettlingStrands& settling : scene.settling) {
      geometries.push_back(m_geometries[pending.geometryOf[settling.vertices]]);
      strands.push_back(settling.strands);
    }
    for(size_t b = 0; b < layout.blases.size(); ++b)
      if(settleOf[b] >= 0) {
        contents[size_t(settleOf[b])].clear();
        for(const uint32_t p : layout.blases[b].parts)
          contents[size_t(settleOf[b])].push_back(partOf(p));
      }
    if(drawn && drawn->m_settle && drawn->m_settle->geometries == geometries && drawn->m_settle->strands == strands
       && drawn->m_settle->contents == contents)
      m_settle = drawn->m_settle;
    else {
      const std::vector<size_t> none(scene.vertices.size(), 0);  // each set's ribbons drawn from its own buffer's start
      SettleTables              tables = settleTables(scene, none, none);
      if(!tables.chains.empty()) {
        // a set's vertices a version before has: its buffer may hold that settle's ribbons, which the frames
        // write, so the first frame that draws it builds the BLASes, the hair put back as styled first
        std::set<uint32_t> made;
        for(const Pending::NewGeometry& geometry : pending.newGeometries)
          made.insert(geometry.geometry);
        pending.settleByFrame = std::ranges::any_of(scene.settling, [&](const scene::SettlingStrands& settling) {
          return !made.contains(pending.geometryOf[settling.vertices]);
        });
        m_settle              = std::make_shared<Settle>();
        m_settle->geometries  = std::move(geometries);
        m_settle->strands     = std::move(strands);
        m_settle->contents    = std::move(contents);
        m_settle->chainCount  = uint32_t(tables.chains.size());
        m_settle->drawnStyled = !pending.settleByFrame;
        uint32_t first        = 0;
        for(const scene::SettlingStrands& settling : scene.settling) {
          const auto count = uint32_t(settling.strands->strandCount());
          m_settle->setStrands.emplace_back(first, count);
          first += count;
        }
        m_settle->blases.resize(scene.settling.size());
        m_settle->setLive = tables.setLive;
        pending.settleParts.resize(scene.settling.size());
        pending.newSettle = true;
        pending.settle    = std::move(tables);
        for(const size_t bytes : settleTableBytes(pending.settle))
          need.buffers += bytes;
      }
    }
    if(!m_settle)
      settleOf.assign(layout.blases.size(), -1);  // none of its strands settle: their BLASes are as the rest
  }
  if(pending.newSettle)
    for(size_t b = 0; b < layout.blases.size(); ++b)
      if(settleOf[b] >= 0) {
        auto [build, sizes]              = buildOf(layout.blases[b].parts, kSettleBuildFlags);
        Settle::SetBlas& blas            = m_settle->blases[size_t(settleOf[b])];
        blas.build                       = std::move(build);
        blas.builtSize                   = sizes.accelerationStructureSize;
        pending.settleParts[settleOf[b]] = layout.blases[b].parts;
        m_settle->scratchSize            = std::max(m_settle->scratchSize, sizes.buildScratchSize);
        need.blases += sizes.accelerationStructureSize;
        // its live hair's, over the head of each part's triangles: the share of its strands drawn as it
        // moves. Sized only: made by the render thread once a settle is drawn so (makeLiveHair), which
        // counts it then, so a hair never drawn moving costs nothing more
        std::vector<uint32_t> counts;
        for(const uint32_t p : layout.blases[b].parts)
          counts.push_back(pending.settle.partLive[p]);
        if(std::ranges::any_of(counts, [](uint32_t count) { return count > 0; })) {
          auto [liveBuild, liveSizes] = buildOf(layout.blases[b].parts, kLiveBuildFlags, &counts);
          blas.liveBuild              = std::move(liveBuild);
          blas.hasLive                = true;
          m_settle->liveScratchSize   = std::max(m_settle->liveScratchSize, liveSizes.buildScratchSize);
        }
      }

  // The BLASes: each layout BLAS's content its parts' triangles, as a ray stops at them or not. The version
  // drawn's (or a prop hidden kept) where it has one of that content (but one built to be refitted, for a
  // polish); one of this version's where two props of a model draw the same; else made as blasMakeOf says:
  // refitted from the drawn one of the same prop and topology when that is refittable (a drag's edit after
  // its first, or one polished since) and they haven't gone far, built to be refitted when there is one,
  // else built and compacted
  std::map<std::vector<Blas::Part>, std::shared_ptr<Blas>>                       drawnByContent;
  std::map<std::pair<uint32_t, std::vector<Blas::Shape>>, std::shared_ptr<Blas>> drawnByShape;
  const auto byContent = [&](const std::shared_ptr<Blas>& blas) {
    drawnByContent.emplace(blas->content, blas);
    drawnByShape.emplace(std::pair(blas->prop, blas->topology()), blas);
  };
  if(drawn)
    std::ranges::for_each(drawn->m_blases, byContent);
  if(hidden)
    std::ranges::for_each(hidden->blases, byContent);
  std::map<std::vector<Blas::Part>, uint32_t> madeByContent;
  std::vector<uint64_t>                       compactedSizes;  // as built, in the order they are
  VkDeviceSize                                batchScratch = 0, largestScratch = 0;
  m_blasOf.resize(layout.blases.size());
  for(size_t b = 0; b < layout.blases.size(); ++b) {
    if(settleOf[b] >= 0) {
      m_blasOf[b] = kSettleBit | uint32_t(settleOf[b]);
      continue;
    }
    const std::vector<uint32_t>& parts = layout.blases[b].parts;
    std::vector<Blas::Part>      content;
    for(const uint32_t p : parts)
      content.push_back(partOf(p));
    if(const auto made = madeByContent.find(content); made != madeByContent.end()) {
      m_blasOf[b] = made->second;
      continue;
    }
    const auto at = uint32_t(m_blases.size());
    madeByContent.emplace(content, at);
    m_blasOf[b] = at;
    if(const auto kept = drawnByContent.find(content);
       kept != drawnByContent.end() && !(polish && kept->second->refittable && !kept->second->compacted)) {
      m_blases.push_back(kept->second);
      ++m_stats.keptBlases;
      continue;
    }
    auto blas     = std::make_shared<Blas>();
    blas->content = std::move(content);
    blas->prop    = propOfPart[parts[0]];
    for(const uint32_t p : parts)
      if(const auto& geometry = m_geometries[pending.geometryOf[scene.parts[p].vertices]];
         std::ranges::find(blas->geometries, geometry) == blas->geometries.end())
        blas->geometries.push_back(geometry);
    // a sample of its vertices, spread over its parts' sets, which a refit of it later is held to
    size_t vertexTotal = 0;
    for(const uint32_t p : parts)
      vertexTotal += scene.vertices[scene.parts[p].vertices].positions.size();
    const size_t stride = std::max<size_t>(1, vertexTotal / kShapeSamples);
    for(const uint32_t p : parts) {
      const std::vector<glm::vec3>& positions = scene.vertices[scene.parts[p].vertices].positions;
      for(size_t v = 0; v < positions.size(); v += stride)
        blas->shape.push_back(positions[v]);
    }
    Pending::NewBlas          made{.blas = at, .parts = parts};
    const auto                was = drawnByShape.find(std::pair(blas->prop, blas->topology()));
    std::optional<BlasBefore> before;
    if(was != drawnByShape.end())
      before = BlasBefore{.refittable = was->second->refittable, .movedFar = movedFar(was->second->shape, blas->shape)};
    made.make = blasMakeOf(polish, before);
    if(made.make == Pending::Make::Refit) {
      made.from   = was->second;
      blas->shape = made.from->shape;  // a refit keeps the tree it was built with: what it is held to
    }
    blas->refittable    = made.make != Pending::Make::Compacted;
    blas->compacted     = made.make == Pending::Make::Compacted || made.make == Pending::Make::Polished;
    auto [build, sizes] = buildOf(parts, blas->refittable ? kRefittableBuildFlags : kCompactedBuildFlags);
    made.build          = std::move(build);
    switch(made.make) {
      case Pending::Make::Compacted:
      case Pending::Make::Polished:
        compactedSizes.push_back(sizes.accelerationStructureSize);
        batchScratch += aligned(sizes.buildScratchSize);
        largestScratch = std::max(largestScratch, aligned(sizes.buildScratchSize));
        ++m_stats.builtBlases;
        break;
      case Pending::Make::Refittable:
        pending.buildScratchSize = std::max(pending.buildScratchSize, aligned(sizes.buildScratchSize));
        ++m_stats.builtBlases;
        break;
      case Pending::Make::Refit:
        pending.buildScratchSize = std::max(pending.buildScratchSize, aligned(sizes.updateScratchSize));
        ++m_stats.refitBlases;
        break;
    }
    need.blases += sizes.accelerationStructureSize;
    m_blases.push_back(std::move(blas));
    pending.newBlases.push_back(std::move(made));
  }
  need.compaction = compactionOverlap(compactedSizes, kCompactBatchBytes);
  // a batch's builds side by side in its scratch, as many as fit (AccelerationStructureBuilder::getScratchSize)
  pending.batchScratchSize = batchScratch <= kCompactScratchBytes ? batchScratch : std::max(largestScratch, kCompactScratchBytes);

  // The TLAS's instances, each BLAS's address written as it stands when the TLAS is built (recordTlasBuild);
  // a part's table entry is its instance's custom index plus its geometry index
  need.buffers += layout.instances.size() * sizeof(VkAccelerationStructureInstanceKHR);
  m_tlasBuild = {.asType = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR};
  m_tlasBuild.addGeometry(m_tlasBuild.makeInstanceGeometry(layout.instances.size(), 0));  // create() puts the instances' address
  const VkAccelerationStructureBuildSizesInfoKHR tlasSizes = m_tlasBuild.finalizeGeometry(dev, kBuildFlags);
  pending.tlasScratchSize                                  = tlasSizes.buildScratchSize;
  need.tlas                                                = tlasSizes.accelerationStructureSize;

  // What changed from the version drawn: a polish draws what it did; the settling hair stays settled when
  // it is the drawn one's and nothing it collides with (every other instance: its BLAS's content, where it
  // stands) moved
  if(drawn) {
    m_change.samePicture = polish;
    using Placed         = std::pair<std::vector<Blas::Part>, std::vector<float>>;
    const auto colliders = [](const GpuScene& version) {
      std::vector<Placed> out;
      for(const BlasLayout::Instance& instance : version.m_layout.instances) {
        const uint32_t blas = version.m_blasOf[instance.blas];
        if(blas & kSettleBit)
          continue;
        std::vector<float> at(kMatrixFloats);
        std::memcpy(at.data(), &instance.toWorld, sizeof(glm::mat4));
        out.emplace_back(version.m_blases[blas]->content, std::move(at));
      }
      std::ranges::sort(out);
      return out;
    };
    m_change.settleKept = m_settle && m_settle == drawn->m_settle && colliders(*this) == colliders(*drawn);
  }
  // scratch for its settle: a settle of its own, or one settled before and put back to settle anew. One
  // the version drawn is still settling has scratch already, which it takes as it is drawn (takeSettleScratch).
  pending.settleScratch = m_settle && (pending.newSettle || (!m_change.settleKept && m_settle->settled.load()));
  if(pending.settleScratch && !pending.newSettle && !m_change.settleKept && m_settle->compacted.load())
    for(const Settle::SetBlas& blas : m_settle->blases)
      need.blases += blas.builtSize;  // settled anew, it is built into ones of their full size again (recordSettleBuild)
  need.scratch = pending.batchScratchSize + pending.buildScratchSize + pending.tlasScratchSize
                 + (pending.settleScratch ? m_settle->scratchSize : 0);

  // The lights, and the emitting triangles as placed, each emissive texture's mean measured once while it
  // lives (the versions before's measures taken on)
  m_measures = drawn && drawn->m_measures ? drawn->m_measures : std::make_shared<Measures>();
  m_measures->prune();
  std::vector<glm::vec3> means(scene.images.size(), glm::vec3(1.0f));
  std::vector<bool>      measured(scene.images.size(), false);
  for(const scene::Material& m : scene.materials)
    if(const std::optional<uint32_t> image = m.emissiveTexture.image; m.emits() && image && !measured[*image]) {
      measured[*image] = true;
      if(slots[*image] == shaderio::kNoTexture)
        continue;
      const auto [at, added] = m_measures->means.try_emplace(scene.images[*image]);
      if(added)
        at->second = imageMean(*scene.images[*image]);
      means[*image] = at->second;
    }
  pending.lights            = gatherLights(scene, layout, means);
  const SceneLights& lights = pending.lights;
  m_lightCount              = uint32_t(lights.lights.size());
  m_emitterCount            = uint32_t(lights.emitters.size());
  need.buffers += lights.lights.size() * sizeof(shaderio::GpuLight) + lights.profiles.size() * sizeof(float);
  if(!lights.emitters.empty())
    need.buffers += lights.emitters.size() * sizeof(shaderio::GpuEmitter) + lights.instanceEmitters.size() * sizeof(uint32_t);
  m_hitOwners = hitOwners(layout, scene);  // what placed what each instance draws, for a pick to say
  // the skin's water and the lamps the haze reaches (render/weather.hpp)
  m_lamps.clear();
  for(const scene::PlacedLight& light : scene.lights)
    if(light.light.type != scene::Light::Type::Directional)
      m_lamps.push_back(light.position);
  if(scene.water)
    pending.water = packedWater(*scene.water);
  need.buffers += pending.water.bytes.size();

  // The materials, and the part table's room (create() writes it, with the buffers' addresses)
  std::vector<shaderio::GpuMaterial>& materials = pending.materials;
  // each normal map's relief measured once while it lives, however many materials read it: -1 not known, 0
  // for a material without one (its normal is its smooth one)
  const auto reliefOf = [&](const scene::Material& m) {
    const std::optional<uint32_t> image = m.normalTexture.image;
    if(!image || slots[*image] == shaderio::kNoTexture)
      return 0.0f;
    const auto [at, added] = m_measures->slopes.try_emplace(scene.images[*image]);
    if(added)
      at->second = normalSlopeVariance(*scene.images[*image]);
    return at->second < 0.0f ? -1.0f : at->second * m.normalScale * m.normalScale;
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
  const uint64_t tableBytes = materials.size() * sizeof(shaderio::GpuMaterial) + layout.entries.size() * sizeof(shaderio::GpuPart);
  need.buffers += tableBytes;
  m_stats.uploadedBytes += tableBytes;

  // What the props hidden drew, of the version drawn's and what they kept before, for when they show again
  pending.hidden     = hiddenOf(scene, drawn.get(), hidden.get(), this);
  m_stats.hiddenKept = pending.hidden ? uint32_t(pending.hidden->geometries.size()) : 0;

  // What it draws but a planet's ground (the placements no prop placed): its materials, their images, its
  // lights, the skin's water, its settling hair and every prop's instance where it stands. The same as the
  // version drawn's with a planet under both: only the ground was streamed in another cut.
  LookHash look;
  look.add(materials);
  look.add(pending.water.bytes);  // (the rain left on a figure's skin is no ground streamed)
  for(const std::shared_ptr<const scene::Image>& image : scene.images)
    look.add(image.get());
  look.add(lights.lights);
  look.add(lights.profiles);
  look.add(m_settle.get());
  for(const BlasLayout::Instance& instance : layout.instances) {
    const uint32_t blas = m_blasOf[instance.blas];
    if(blas & kSettleBit) {
      look.add(instance.toWorld);
      continue;
    }
    if(m_blases[blas]->prop == 0)
      continue;
    look.add(m_blases[blas]->prop);
    look.add(instance.toWorld);
    for(const Blas::Part& part : m_blases[blas]->content) {
      look.add(part.geometry);
      look.add(part.list);
      look.add(part.opaque);
    }
  }
  m_look                  = look.value;
  m_change.groundStreamed = drawn && !polish && m_world && drawn->m_world && m_look == drawn->m_look;
  return {};
}

std::string GpuScene::create(nvvk::ResourceAllocator& alloc, std::vector<Upload>& uploads) {
  if(!m_pending)
    return "the scene's GPU build wasn't planned";
  Pending&                  pending = *m_pending;
  const scene::RenderScene& scene   = *pending.scene;
  const BlasLayout&         layout  = m_layout;
  m_alloc                           = &alloc;
  auto fail                         = [&](std::string_view what, VkResult result) {
    destroy();
    return std::format("{} ({})", what, string_VkResult(result));
  };

  // The new vertex sets' buffers
  VkResult r = VK_SUCCESS;
  for(const Pending::NewGeometry& made : pending.newGeometries) {
    Geometry& geometry = *m_geometries[made.geometry];
    geometry.alloc     = &alloc;
    if(r = alloc.createBuffer(geometry.buffer, geometry.bytes, kGeometryUsage); r != VK_SUCCESS)
      return fail("the scene's geometry doesn't fit in GPU memory", r);
    if(geometry.newStill) {
      geometry.still->alloc = &alloc;
      if(r = alloc.createBuffer(geometry.still->buffer, std::max(geometry.still->bytes, kSectionAlignment), kGeometryUsage);
         r != VK_SUCCESS)
        return fail("the scene's geometry doesn't fit in GPU memory", r);
    }
  }

  // The new BLASes' geometry where it is now; those built to be refitted, and the refits, made (build()
  // makes the compacted ones)
  const auto addressesOf = [&](nvvk::AccelerationStructureBuildData& build, const std::vector<uint32_t>& parts) {
    for(size_t g = 0; g < parts.size(); ++g) {
      const uint32_t  p        = parts[g];
      const Geometry& geometry = *m_geometries[pending.geometryOf[scene.parts[p].vertices]];
      VkAccelerationStructureGeometryTrianglesDataKHR& triangles = build.asGeometry[g].geometry.triangles;
      triangles.vertexData.deviceAddress                         = geometry.positions();
      triangles.indexData.deviceAddress                          = geometry.indices(pending.listOf[p]);
    }
  };
  for(Pending::NewBlas& made : pending.newBlases) {
    addressesOf(made.build, made.parts);
    Blas& blas = *m_blases[made.blas];
    blas.alloc = &alloc;
    if(made.make == Pending::Make::Refittable || made.make == Pending::Make::Refit)
      if(r = alloc.createAcceleration(blas.accel, made.build.makeCreateInfo()); r != VK_SUCCESS)
        return fail("a BLAS doesn't fit in GPU memory", r);
  }

  // A settle of its own: its tables, its BLASes and the query pool their compacted sizes are asked into
  const SettleTables& settle = pending.settle;
  if(pending.newSettle) {
    m_settle->alloc                                       = &alloc;
    m_settle->device                                      = m_device;
    const std::array<size_t, kSettleTables>        bytes  = settleTableBytes(settle);
    const std::array<nvvk::Buffer*, kSettleTables> tables = m_settle->tables();
    for(size_t t = 0; t < kSettleTables && r == VK_SUCCESS; ++t)
      r = alloc.createBuffer(*tables[t], bytes[t], kTableUsage | VK_BUFFER_USAGE_2_TRANSFER_SRC_BIT);
    if(r != VK_SUCCESS)
      return fail("the settling strands' tables don't fit in GPU memory", r);
    for(size_t s = 0; s < m_settle->blases.size(); ++s) {
      Settle::SetBlas& blas = m_settle->blases[s];
      addressesOf(blas.build, pending.settleParts[s]);
      if(r = alloc.createAcceleration(blas.accel, blas.build.makeCreateInfo()); r != VK_SUCCESS)
        return fail("a BLAS doesn't fit in GPU memory", r);
      if(blas.hasLive)
        addressesOf(blas.liveBuild, pending.settleParts[s]);  // the live BLAS itself made once it is drawn
    }
    m_settle->countBlases();
    const VkQueryPoolCreateInfo queryInfo{.sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                          .queryType  = kCompactedSizeQuery,
                                          .queryCount = uint32_t(m_settle->blases.size())};
    if(r = vkCreateQueryPool(m_device, &queryInfo, nullptr, &m_settle->queries); r != VK_SUCCESS)
      return fail("the settling strands' queries could not be made", r);
  }
  if(pending.settleScratch) {
    nvvk::Buffer scratch;
    if(r = alloc.createBuffer(scratch, m_settle->scratchSize, kScratchUsage, VMA_MEMORY_USAGE_AUTO, {}, pending.scratchAlignment);
       r != VK_SUCCESS)
      return fail("the settle's scratch memory doesn't fit in GPU memory", r);
    setSettleScratch(scratch);
  }

  // The TLAS's instances, written by the CPU before its first build, and updated by the frames' commands
  // after; the TLAS, and its builds' scratch
  r = alloc.createBuffer(m_instances, std::max<size_t>(layout.instances.size(), 1) * sizeof(VkAccelerationStructureInstanceKHR),
                         VK_BUFFER_USAGE_2_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_2_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR
                             | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT,
                         VMA_MEMORY_USAGE_AUTO,
                         VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
  if(r != VK_SUCCESS)
    return fail("the TLAS's instances don't fit in GPU memory", r);
  m_tlasBuild.asGeometry[0].geometry.instances.data.deviceAddress = m_instances.address;
  if(r = alloc.createAcceleration(m_tlas, m_tlasBuild.makeCreateInfo()); r != VK_SUCCESS)
    return fail("the TLAS doesn't fit in GPU memory", r);
  if(r = alloc.createBuffer(m_tlasScratch, std::max(pending.tlasScratchSize, pending.scratchAlignment), kScratchUsage,
                            VMA_MEMORY_USAGE_AUTO, {}, pending.scratchAlignment);
     r != VK_SUCCESS)
    return fail("the TLAS's scratch memory doesn't fit in GPU memory", r);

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

  // The part table, in the layout's entry order, each entry where its set and triangles are
  std::vector<shaderio::GpuPart>& parts = pending.parts;
  parts.reserve(layout.entries.size());
  const std::vector<uint32_t> props = entryProps(layout, scene);
  const std::vector<uint32_t> nodes = entryNodes(layout, scene);
  for(size_t e = 0; e < layout.entries.size(); ++e) {
    const uint32_t  p        = layout.entries[e];
    const Geometry& geometry = *m_geometries[pending.geometryOf[scene.parts[p].vertices]];
    parts.push_back({.positions     = geometry.positions(),
                     .normals       = geometry.normals(),
                     .texCoords     = geometry.texCoords(),
                     .tangents      = geometry.tangents(),
                     .colors        = geometry.colors(),
                     .indices       = geometry.indices(pending.listOf[p]),
                     .material      = scene.parts[p].material,
                     .emitterOffset = lights.entryEmitters[e],
                     .prop          = props[e],
                     .node          = nodes[e]});
  }
  r = alloc.createBuffer(m_parts, std::max<size_t>(parts.size(), 1) * sizeof(shaderio::GpuPart), kTableUsage);
  if(r == VK_SUCCESS)
    r = alloc.createBuffer(m_materials, std::max<size_t>(pending.materials.size(), 1) * sizeof(shaderio::GpuMaterial), kTableUsage);
  if(r == VK_SUCCESS && !pending.water.bytes.empty())
    r = alloc.createBuffer(m_water, pending.water.bytes.size(), kTableUsage);
  if(r != VK_SUCCESS)
    return fail("the part table doesn't fit in GPU memory", r);
  m_waterLayout = {
      .cells = pending.water.cells, .refs = pending.water.refs, .items = pending.water.items, .grids = pending.water.grids};

  // The textures: a version before's whole, or a set of its own over the images it shares and those it
  // makes (each with all its levels), read through one sampler (glTF's default: linear, mipmapped, repeating)
  if(pending.reuse)
    m_textures = pending.reuse;
  else {
    auto textures = std::make_shared<Textures>(m_device);
    m_textures    = textures;  // freed on a failure from here on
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
      r = makeTextureSet(m_device, textures->layout, uint32_t(pending.slotImages.size()), textures->pool, textures->set);
    if(r != VK_SUCCESS)
      return fail("the scene's textures' set could not be made", r);
    textures->images = pending.slotImages;
    for(const uint32_t slot : pending.newSlots) {
      const scene::Image&         image     = *scene.images[pending.slotSource[slot]];
      const VkImageCreateInfo     imageInfo = imageInfoOf(image);
      const VkImageViewCreateInfo viewInfo{
          .sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
          .viewType         = VK_IMAGE_VIEW_TYPE_2D,
          .format           = imageInfo.format,
          .components       = {swizzleOf(image.swizzle[0]), swizzleOf(image.swizzle[1]), swizzleOf(image.swizzle[2]),
                               swizzleOf(image.swizzle[3])},
          .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, imageInfo.mipLevels, 0, 1},
      };
      auto made   = std::make_shared<TextureImage>();
      made->alloc = &alloc;
      if(r = alloc.createImage(made->image, imageInfo, viewInfo); r != VK_SUCCESS) {
        made->alloc = nullptr;
        return fail("the scene's textures don't fit in GPU memory", r);
      }
      for(const std::vector<std::byte>& level : image.levels)
        made->bytes += level.size();
      VmaAllocationInfo allocation{};
      vmaGetAllocationInfo(alloc, made->image.allocation, &allocation);
      made->memory           = allocation.size;
      textures->images[slot] = std::move(made);
    }
    std::vector<VkDescriptorImageInfo> textureInfos;
    for(const std::shared_ptr<TextureImage>& image : textures->images) {
      textures->bytes += image->bytes;
      textures->memory += image->memory;
      textureInfos.push_back({.sampler     = textures->sampler,
                              .imageView   = image->image.descriptor.imageView,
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

  // What the caller copies in: each new vertex set and its triangles where they were placed above, the
  // tables, and each new image's levels
  uploads.clear();
  for(const Pending::NewGeometry& made : pending.newGeometries) {
    const Geometry&        geometry = *m_geometries[made.geometry];
    const scene::Vertices& set      = scene.vertices[made.set];
    const VkBuffer         buffer   = geometry.buffer.buffer;
    uploads.push_back({buffer, 0, bytesOf(set.positions)});
    if(geometry.hasNormals)
      uploads.push_back({buffer, geometry.normalsAt, bytesOf(set.normals)});
    if(geometry.hasTangents)
      uploads.push_back({buffer, geometry.tangentsAt, bytesOf(set.tangents)});
    if(geometry.hasColors)
      uploads.push_back({buffer, geometry.colorsAt, bytesOf(set.colors)});
    if(!geometry.newStill)
      continue;  // what doesn't move is a geometry before's
    const Geometry::Still& still = *geometry.still;
    if(still.hasTexCoords)
      uploads.push_back({still.buffer.buffer, still.texCoordsAt, bytesOf(set.texCoords)});
    for(size_t l = 0; l < made.lists.size(); ++l)
      uploads.push_back({still.buffer.buffer, still.lists[l].offset, bytesOf(scene.parts[made.lists[l]].indices.items())});
  }
  if(pending.newSettle) {
    uploads.push_back({m_settle->chains.buffer, 0, bytesOf(settle.chains)});
    uploads.push_back({m_settle->dynamics.buffer, 0, bytesOf(settle.dynamics)});
    for(nvvk::Buffer* points : {&m_settle->position, &m_settle->previous, &m_settle->initial})
      uploads.push_back({points->buffer, 0, bytesOf(settle.position)});
    uploads.push_back({m_settle->rest.buffer, 0, bytesOf(settle.rest)});
    uploads.push_back({m_settle->cageOf.buffer, 0, bytesOf(settle.cageOf)});
    uploads.push_back({m_settle->cage.buffer, 0, bytesOf(settle.cage)});
    uploads.push_back({m_settle->restCage.buffer, 0, bytesOf(settle.cage)});
    uploads.push_back({m_settle->ribbonStrands.buffer, 0, bytesOf(settle.strands)});
    uploads.push_back({m_settle->ribbonSets.buffer, 0, bytesOf(settle.sets)});
    uploads.push_back({m_settle->pointCage.buffer, 0, bytesOf(settle.pointCage)});
    uploads.push_back({m_settle->halfWidth.buffer, 0, bytesOf(settle.halfWidth)});
    uploads.push_back({m_settle->shift.buffer, 0, bytesOf(settle.shift)});
    if(!settle.live.empty())
      uploads.push_back({m_settle->live.buffer, 0, bytesOf(settle.live)});
  }
  uploads.push_back({m_parts.buffer, 0, bytesOf(parts)});
  uploads.push_back({m_materials.buffer, 0, bytesOf(pending.materials)});
  if(!pending.water.bytes.empty())
    uploads.push_back({m_water.buffer, 0, std::span<const std::byte>(pending.water.bytes)});
  if(!lights.lights.empty())
    uploads.push_back({m_lights.buffer, 0, bytesOf(lights.lights)});
  if(!lights.profiles.empty())
    uploads.push_back({m_lightProfiles.buffer, 0, bytesOf(lights.profiles)});
  if(!lights.emitters.empty()) {
    uploads.push_back({m_emitters.buffer, 0, bytesOf(lights.emitters)});
    uploads.push_back({m_instanceEmitters.buffer, 0, bytesOf(lights.instanceEmitters)});
  }
  for(const uint32_t slot : pending.newSlots) {
    const scene::Image& image  = *scene.images[pending.slotSource[slot]];
    const VkExtent3D    block  = vkuFormatTexelBlockExtent(VkFormat(image.format));
    const auto          levels = uint32_t(image.levels.size());
    for(uint32_t level = 0; level < levels; ++level)
      uploads.push_back({.buffer     = VK_NULL_HANDLE,
                         .offset     = 0,
                         .bytes      = image.levels[level],
                         .image      = m_textures->images[slot]->image.image,
                         .level      = level,
                         .levels     = levels,
                         .extent     = {std::max(image.width >> level, 1u), std::max(image.height >> level, 1u)},
                         .block      = {block.width, block.height},
                         .blockBytes = vkuFormatTexelBlockSize(VkFormat(image.format))});
  }

  m_stats.triangles       = scene.placedTriangleCount();
  m_stats.parts           = uint32_t(scene.parts.size());
  m_stats.blases          = uint32_t(m_blases.size() + (m_settle ? m_settle->blases.size() : 0));
  m_stats.instances       = uint32_t(layout.instances.size());
  m_stats.textures        = uint32_t(m_textures->images.size());
  m_stats.lights          = m_lightCount;
  m_stats.emitters        = m_emitterCount;
  m_stats.settlingStrands = m_settle ? m_settle->chainCount : 0;
  m_stats.textureBytes    = m_textures->bytes;
  return {};
}

std::string GpuScene::build(const Run& run) {
  Pending& pending = *m_pending;
  bool     first   = true;  // the first commands to run wait for the uploads' copies
  if(std::string error = buildCompacted(run, first); !error.empty())
    return error;
  // the BLASes built to be refitted and the refits, one after another in one scratch; a settle's own
  // BLASes; the new images taken in for the path tracer to read
  nvvk::Buffer scratch;
  VkResult     r = VK_SUCCESS;
  if(pending.buildScratchSize > 0)
    r = m_alloc->createBuffer(scratch, pending.buildScratchSize, kScratchUsage, VMA_MEMORY_USAGE_AUTO, {}, pending.scratchAlignment);
  if(r == VK_SUCCESS)
    r = run([&](VkCommandBuffer cmd) {
      if(std::exchange(first, false))
        copiesToBuildsBarrier(cmd);
      for(Pending::NewBlas& made : pending.newBlases) {
        const VkAccelerationStructureKHR into = m_blases[made.blas]->accel.accel;
        if(made.make == Pending::Make::Refittable)
          made.build.cmdBuildAccelerationStructure(cmd, into, scratch.address);
        else if(made.make == Pending::Make::Refit) {
          // the version before's BLAS of the same topology refitted into this one: the frames still trace that
          VkAccelerationStructureBuildGeometryInfoKHR info       = made.build.buildInfo;
          info.mode                                              = VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR;
          info.srcAccelerationStructure                          = made.from->accel.accel;
          info.dstAccelerationStructure                          = into;
          info.scratchData.deviceAddress                         = scratch.address;
          info.pGeometries                                       = made.build.asGeometry.data();
          info.geometryCount                                     = uint32_t(made.build.asGeometry.size());
          const VkAccelerationStructureBuildRangeInfoKHR* ranges = made.build.asBuildRangeInfo.data();
          vkCmdBuildAccelerationStructuresKHR(cmd, 1, &info, &ranges);
          buildToBuildBarrier(cmd);
        }
      }
      if(pending.newSettle && !pending.settleByFrame)
        for(Settle::SetBlas& blas : m_settle->blases) {
          blas.build.cmdBuildAccelerationStructure(cmd, blas.accel.accel, m_settleScratch.address);
          buildToBuildBarrier(cmd);  // they share the scratch
        }
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                    VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
      std::vector<VkImageMemoryBarrier2> toRead;
      for(const uint32_t slot : pending.newSlots) {
        const nvvk::Image& image = m_textures->images[slot]->image;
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
      }
      if(!toRead.empty()) {
        const VkDependencyInfo dependency{.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                          .imageMemoryBarrierCount = uint32_t(toRead.size()),
                                          .pImageMemoryBarriers    = toRead.data()};
        vkCmdPipelineBarrier2(cmd, &dependency);
      }
      return VK_SUCCESS;
    });
  m_alloc->destroyBuffer(scratch);
  if(r != VK_SUCCESS)
    return std::format("the scene's build failed on the GPU ({})", string_VkResult(r));
  if(pending.newSettle)
    m_settle->built = !pending.settleByFrame;  // not yet drawn: no frame reads it
  std::set<const void*> seen;
  m_stats.accelerationBytes = m_tlas.buffer.bufferSize;
  for(const std::shared_ptr<Blas>& blas : m_blases)
    if(seen.insert(blas.get()).second)
      m_stats.accelerationBytes += blas->accel.buffer.bufferSize;
  if(m_settle)
    m_stats.accelerationBytes += m_settle->blasBytes.load();  // a settle shared is the render thread's to rebuild
  return {};
}

std::string GpuScene::buildCompacted(const Run& run, bool& first) {
  Pending&              pending = *m_pending;
  std::vector<uint32_t> compacted;  // of pending.newBlases
  for(uint32_t i = 0; i < pending.newBlases.size(); ++i)
    if(pending.newBlases[i].make == Pending::Make::Compacted || pending.newBlases[i].make == Pending::Make::Polished)
      compacted.push_back(i);
  if(compacted.empty())
    return {};
  // nvvk's builder takes them as one list, and makes their BLASes as it builds them
  std::vector<nvvk::AccelerationStructureBuildData> builds;
  builds.reserve(compacted.size());
  for(const uint32_t i : compacted)
    builds.push_back(std::move(pending.newBlases[i].build));
  std::vector<nvvk::AccelerationStructure> blases(builds.size());
  nvvk::AccelerationStructureBuilder       builder;
  builder.init(m_alloc);
  nvvk::Buffer scratch;
  // however it ends: each BLAS made where destroy() frees it, and what only the builds needed freed
  const auto keep = [&] {
    for(size_t i = 0; i < blases.size(); ++i)
      m_blases[pending.newBlases[compacted[i]].blas]->accel = blases[i];
    builder.deinit();  // the BLASes as built that were compacted, if a failure left any
    m_alloc->destroyBuffer(scratch);
  };

  VkResult r = m_alloc->createBuffer(scratch, pending.batchScratchSize, kScratchUsage, VMA_MEMORY_USAGE_AUTO, {},
                                     builder.getScratchAlignment());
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

void GpuScene::built(double buildMs) {
  m_pending.reset();  // and the version drawn it held: what it shares is held by it now
  m_stats.buildMs = buildMs;
}

VkDeviceAddress GpuScene::settleBlasAddress(uint32_t set) const {
  const Settle::SetBlas& blas = m_settle->blases[set];
  if(m_settle->drawnLive && blas.hasLive)
    return blas.liveAccel.address;                  // its hair is moving: the share of it drawn this frame
  return m_settle->built ? blas.accel.address : 0;  // an instance of none is inactive
}

void GpuScene::writeInstances() {
  std::vector<VkAccelerationStructureInstanceKHR> rows;
  rows.reserve(m_layout.instances.size());
  for(const BlasLayout::Instance& placed : m_layout.instances) {
    const uint32_t                     blas     = m_blasOf[placed.blas];
    const bool                         settling = (blas & kSettleBit) != 0;
    VkAccelerationStructureInstanceKHR instance{};
    instance.transform           = nvvk::toTransformMatrixKHR(placed.toWorld);
    instance.instanceCustomIndex = m_layout.blases[placed.blas].firstEntry;
    // what settles isn't seen by the strands' collisions (shaders/strand_settle.h), nor is a planet's grass
    // (which a shadow ray may leave out too: GpuWorld::shadowMask); every other ray of the path tracer sees them
    instance.mask                                   = settling          ? shaderio::kSettlingMask :
                                                      placed.shadowless ? shaderio::kWorldShadowlessMask :
                                                                          shaderio::kSettleCollisionMask;
    instance.instanceShaderBindingTableRecordOffset = 0;
    instance.flags                                  = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    instance.accelerationStructureReference = settling ? settleBlasAddress(blas & ~kSettleBit) : m_blases[blas]->accel.address;
    rows.push_back(instance);
  }
  const std::span<const std::byte> bytes = bytesOf(rows);
  if(!bytes.empty()) {
    std::memcpy(m_instances.mapping, bytes.data(), bytes.size());
    if(m_alloc->isNonCoherentlyMapped(m_instances))
      m_alloc->flushBuffer(m_instances, 0, bytes.size());
  }
}

void GpuScene::recordTlasBuild(VkCommandBuffer cmd) {
  if(empty())
    return;
  if(!m_tlasBuilt) {
    // its first build: nothing has read the instances yet, so the CPU writes them
    writeInstances();
  } else {
    // a build before may still be reading them: they are written by this frame's commands, in order
    constexpr size_t kRow = sizeof(VkAccelerationStructureInstanceKHR);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR,
                  VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    for(size_t i = 0; i < m_layout.instances.size(); ++i) {
      const uint32_t blas = m_blasOf[m_layout.instances[i].blas];
      if(!(blas & kSettleBit))
        continue;  // only a settling set's BLAS moves
      const VkDeviceAddress address = settleBlasAddress(blas & ~kSettleBit);
      vkCmdUpdateBuffer(cmd, m_instances.buffer,
                        i * kRow + offsetof(VkAccelerationStructureInstanceKHR, accelerationStructureReference),
                        sizeof(address), &address);
    }
    // a build reads its instances as a shader reads (the spec's build input access)
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                  VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT);
  }
  // after the frames before it: what they read of the TLAS, and the builds of what it is built over
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
  m_tlasBuild.cmdBuildAccelerationStructure(cmd, m_tlas.accel, m_tlasScratch.address);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT);
  m_tlasBuilt = true;
}

shaderio::SettlePush GpuScene::settlePush() const {
  if(!m_settle)
    return {};
  return {.chains     = m_settle->chains.address,
          .dynamics   = m_settle->dynamics.address,
          .position   = m_settle->position.address,
          .previous   = m_settle->previous.address,
          .rest       = m_settle->rest.address,
          .cageOf     = m_settle->cageOf.address,
          .cage       = m_settle->cage.address,
          .parts      = m_parts.address,
          .chainCount = m_settle->chainCount};
}

uint32_t GpuScene::ribbonSets() const {
  return m_settle ? uint32_t(m_settle->setStrands.size()) : 0;
}

shaderio::RibbonPush GpuScene::ribbonPush(uint32_t set) const {
  const Geometry& geometry = *m_settle->geometries[set];
  return {.strands     = m_settle->ribbonStrands.address,
          .sets        = m_settle->ribbonSets.address,
          .cage        = m_settle->cage.address,
          .pointCage   = m_settle->pointCage.address,
          .halfWidth   = m_settle->halfWidth.address,
          .shift       = m_settle->shift.address,
          .positions   = geometry.positions(),
          .normals     = geometry.normals(),
          .live        = m_settle->live.address,
          .strandCount = m_settle->setStrands[set].second,
          .firstStrand = m_settle->setStrands[set].first,
          .widen       = 1.0f,
          .byLive      = 0};
}

bool GpuScene::settlesLive() const {
  return m_settle && std::ranges::any_of(m_settle->blases, [](const Settle::SetBlas& blas) { return blas.hasLive; });
}

bool GpuScene::drawnLive() const {
  return m_settle && m_settle->drawnLive;
}

shaderio::RibbonPush GpuScene::liveRibbonPush(uint32_t set) const {
  shaderio::RibbonPush      push = ribbonPush(set);
  const SettleTables::Live& live = m_settle->setLive[set];
  // a set with no live BLAS draws none: its own stays as it was drawn last
  push.strandCount = m_settle->blases[set].hasLive ? live.count : 0;
  push.firstStrand = live.first;
  push.widen       = 1.0f / live.share;  // as wide as the strands each stands for
  push.byLive      = 1;
  return push;
}

GpuScene::Replaced& GpuScene::replaced() {
  if(!m_replaced) {
    m_replaced        = std::make_shared<Replaced>();
    m_replaced->alloc = m_alloc;
  }
  return *m_replaced;
}

bool GpuScene::ensureSettleScratch(VkDeviceSize bytes) {
  if(m_settleScratch.buffer && m_settleScratch.bufferSize >= bytes)
    return true;
  nvvk::Buffer scratch;
  if(m_alloc->createBuffer(scratch, bytes, kScratchUsage, VMA_MEMORY_USAGE_AUTO, {}, m_scratchAlignment) != VK_SUCCESS)
    return false;
  if(m_settleScratch.buffer)
    replaced().buffers.push_back(m_settleScratch);  // too small: the frames before may still build in it
  setSettleScratch(scratch);
  return true;
}

bool GpuScene::makeLiveHair() {
  if(!m_settle || !m_alloc || !settlesLive())
    return false;
  if(!ensureSettleScratch(std::max(m_settle->scratchSize, m_settle->liveScratchSize)))
    return false;
  std::vector<Settle::SetBlas*> made;
  for(Settle::SetBlas& blas : m_settle->blases) {
    if(!blas.hasLive || blas.liveAccel.accel)
      continue;
    if(m_alloc->createAcceleration(blas.liveAccel, blas.liveBuild.makeCreateInfo()) != VK_SUCCESS) {
      for(Settle::SetBlas* b : made)
        m_alloc->destroyAcceleration(b->liveAccel);  // never built nor traced
      return false;
    }
    made.push_back(&blas);
  }
  if(!made.empty())
    m_settle->countBlases();  // for the build thread's memory check
  return true;
}

void GpuScene::recordLiveBuild(VkCommandBuffer cmd) {
  if(!m_settle || !m_alloc || !settlesLive())
    return;
  // the live ribbons as written, for the builds to read; the last frame's reads of the structures done
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR
                    | VK_ACCESS_2_SHADER_READ_BIT);
  for(Settle::SetBlas& blas : m_settle->blases)
    if(blas.hasLive) {
      blas.liveBuild.cmdBuildAccelerationStructure(cmd, blas.liveAccel.accel, m_settleScratch.address);
      buildToBuildBarrier(cmd);  // they share the scratch
    }
  m_settle->drawnLive = true;
  recordTlasBuild(cmd);
}

void GpuScene::recordSettleReset(VkCommandBuffer cmd) {
  if(!m_settle)
    return;
  // after the frames before it have read them
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
  const auto copy = [&](const nvvk::Buffer& from, const nvvk::Buffer& to) {
    const VkBufferCopy region{.size = from.bufferSize};
    vkCmdCopyBuffer(cmd, from.buffer, to.buffer, 1, &region);
  };
  copy(m_settle->initial, m_settle->position);
  copy(m_settle->initial, m_settle->previous);
  copy(m_settle->restCage, m_settle->cage);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

void GpuScene::recordSettleBuild(VkCommandBuffer cmd) {
  if(!m_settle || !m_alloc)
    return;
  // its builds' scratch, let go once it last settled: made again here (Settle dForce hair turned on again)
  if(!ensureSettleScratch(m_settle->scratchSize)) {
    LOGE("GPU scene: the settle's scratch memory doesn't fit in GPU memory: the hair is drawn as it was\n");
    return;
  }
  // the ribbons as written, for the builds to read; the last frame's reads of the structures done
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR
                    | VK_ACCESS_2_SHADER_READ_BIT);
  for(Settle::SetBlas& blas : m_settle->blases) {
    // a compacted one is too small to build into: built into one of its full size, which takes its place
    if(blas.compacted) {
      nvvk::AccelerationStructure full;
      if(m_alloc->createAcceleration(full, blas.build.makeCreateInfo()) != VK_SUCCESS) {
        LOGE("GPU scene: a settling BLAS doesn't fit in GPU memory: the hair is drawn as it was\n");
        continue;
      }
      replaced().accels.push_back(std::exchange(blas.accel, full));
      blas.compacted = false;
    }
    blas.build.cmdBuildAccelerationStructure(cmd, blas.accel.accel, m_settleScratch.address);
    buildToBuildBarrier(cmd);
  }
  m_settle->compacted = std::ranges::any_of(m_settle->blases, [](const Settle::SetBlas& blas) { return blas.compacted; });
  m_settle->built     = true;
  m_settle->drawnLive = false;  // the hair whole again: the TLAS's rows back on the sets' own BLASes
  // so its live BLASes go, once the frames that traced them are done; made again by a live settle anew
  for(Settle::SetBlas& blas : m_settle->blases)
    if(blas.liveAccel.accel)
      replaced().accels.push_back(std::exchange(blas.liveAccel, {}));
  m_settle->countBlases();
  recordTlasBuild(cmd);
  // what each would compact to, asked once the builds are done; read back by compactSettled
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
  std::vector<VkAccelerationStructureKHR> built;
  for(const Settle::SetBlas& blas : m_settle->blases)
    built.push_back(blas.accel.accel);
  vkCmdResetQueryPool(cmd, m_settle->queries, 0, uint32_t(built.size()));
  vkCmdWriteAccelerationStructuresPropertiesKHR(cmd, uint32_t(built.size()), built.data(), kCompactedSizeQuery,
                                                m_settle->queries, 0);
  m_settle->queried      = true;
  m_settle->compactTries = 0;
}

bool GpuScene::compactSettled(VkCommandBuffer cmd) {
  if(!m_settle || !m_settle->settled.load() || !m_alloc)
    return true;
  std::vector<VkDeviceSize> sizes(m_settle->blases.size(), 0);
  // the frame that asked is done, so the answers are in: read without waiting, else tried again next frame
  // (a few times: then left as built, the scratch let go all the same)
  if(m_settle->queried) {
    const VkResult r =
        vkGetQueryPoolResults(m_device, m_settle->queries, 0, uint32_t(sizes.size()), sizes.size() * sizeof(VkDeviceSize),
                              sizes.data(), sizeof(VkDeviceSize), VK_QUERY_RESULT_64_BIT);
    if(r == VK_NOT_READY && ++m_settle->compactTries < kCompactTries)
      return false;
    if(r != VK_SUCCESS) {
      LOGW("GPU scene: the settled hair's compacted sizes couldn't be read (%s): its BLASes are kept as built\n",
           string_VkResult(r));
      std::ranges::fill(sizes, 0);
    }
  }
  m_settle->queried = false;
  bool moved        = false;
  for(size_t s = 0; s < m_settle->blases.size(); ++s) {
    Settle::SetBlas& blas = m_settle->blases[s];
    if(blas.compacted || sizes[s] == 0 || sizes[s] >= blas.accel.buffer.bufferSize)
      continue;
    nvvk::AccelerationStructure                compact;
    const VkAccelerationStructureCreateInfoKHR info{.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
                                                    .size  = sizes[s],
                                                    .type  = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR};
    if(m_alloc->createAcceleration(compact, info) != VK_SUCCESS)
      continue;  // kept as built
    const VkCopyAccelerationStructureInfoKHR copy{.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR,
                                                  .src   = blas.accel.accel,
                                                  .dst   = compact.accel,
                                                  .mode  = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR};
    vkCmdCopyAccelerationStructureKHR(cmd, &copy);
    LOGI("GPU scene: a settled hair's BLAS compacted from %.0f MB to %.0f MB\n",
         double(blas.accel.buffer.bufferSize) / kBytesPerMb, double(sizes[s]) / kBytesPerMb);
    replaced().accels.push_back(std::exchange(blas.accel, compact));
    blas.compacted = true;
    moved          = true;
  }
  if(moved) {
    m_settle->compacted = true;
    m_settle->countBlases();
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                  VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    recordTlasBuild(cmd);
  }
  // settled: its builds' scratch goes, made again by what settles it anew
  if(m_settleScratch.buffer) {
    replaced().buffers.push_back(m_settleScratch);
    setSettleScratch({});
  }
  return true;
}

}  // namespace fv::render
