#include "engine/io/image_decode.hpp"

#include "engine/core/mapped_file.hpp"
#include "engine/core/parallel.hpp"
#include "engine/io/tiff.hpp"

#include <nvimageformats/nv_ktx.h>
#include <nvimageformats/texture_formats.h>
#include <vulkan/utility/vk_format_utils.h>
#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

namespace fv::io {

namespace {
// stb_image's allocations: a thread's large blocks kept for the image it decodes next, rather than
// given back to the system and asked of it again. A block that large comes fresh from the system a
// page at a time, each zeroed as it is first touched: a 4K JPEG's pixels and planes are 100 to 200
// MB of them, faulted in afresh for every image. (With its pixels no longer copied, this took a
// set's 190 images from 2.3 s to 1.4 s.)
namespace stb_blocks {
// The least block kept, bytes: a 512 x 512 plane; smaller ones are the heap's to recycle
constexpr size_t kKeptFrom = size_t(1) << 20;
// The most bytes a thread keeps: a 4K progressive JPEG's blocks (its pixels, planes and
// coefficients); an 8K image's larger ones go back to the system
constexpr size_t kMostKept = size_t(256) << 20;
// A block's header before what stb_image is given: its capacity, in a malloc alignment's room
constexpr size_t kHeader = alignof(std::max_align_t);
// A block kept is given for a size from half its capacity up, so a large one isn't held by a small ask
constexpr size_t kMostWaste = 2;

struct Kept {
  std::vector<std::byte*> blocks;  // each from its header
  size_t                  bytes = 0;
  Kept()                        = default;
  Kept(const Kept&)             = delete;
  Kept& operator=(const Kept&)  = delete;
  ~Kept() { clear(); }
  void clear() {
    for(std::byte* block : blocks)
      std::free(block);
    blocks.clear();
    bytes = 0;
  }
};
thread_local Kept t_kept;

size_t capacityOf(const std::byte* block) {
  size_t capacity = 0;
  std::memcpy(&capacity, block, sizeof(capacity));
  return capacity;
}

void* allocate(size_t size) {
  // a pool thread that decoded keeps its blocks until it runs out of work, then gives them back
  static const bool kReleasedWhenIdle = (core::releaseWhenIdle(&releaseDecodeScratch), true);
  (void)kReleasedWhenIdle;
  if(size >= kKeptFrom) {
    auto best = t_kept.blocks.end();
    for(auto at = t_kept.blocks.begin(); at != t_kept.blocks.end(); ++at)
      if(const size_t capacity = capacityOf(*at); capacity >= size && capacity <= size * kMostWaste
                                                  && (best == t_kept.blocks.end() || capacity < capacityOf(*best)))
        best = at;
    if(best != t_kept.blocks.end()) {
      std::byte* block = *best;
      t_kept.bytes -= capacityOf(block);
      t_kept.blocks.erase(best);
      return block + kHeader;
    }
  }
  auto* block = static_cast<std::byte*>(std::malloc(size + kHeader));
  if(!block)
    return nullptr;
  std::memcpy(block, &size, sizeof(size));
  return block + kHeader;
}

void release(void* given) {
  if(!given)
    return;
  std::byte*   block    = static_cast<std::byte*>(given) - kHeader;
  const size_t capacity = capacityOf(block);
  if(capacity >= kKeptFrom && t_kept.bytes + capacity <= kMostKept) {
    t_kept.blocks.push_back(block);
    t_kept.bytes += capacity;
    return;
  }
  std::free(block);
}

void* reallocate(void* given, size_t size) {
  if(!given)
    return allocate(size);
  const size_t capacity = capacityOf(static_cast<std::byte*>(given) - kHeader);
  if(size <= capacity)
    return given;
  void* grown = allocate(size);
  if(grown) {
    std::memcpy(grown, given, capacity);
    release(given);
  }
  return grown;
}
}  // namespace stb_blocks
}  // namespace
}  // namespace fv::io

// stb_image's code, here only: the PNG and JPEG readers, and Radiance HDR's for environments; its
// memory from stb_blocks
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_HDR
#define STBI_MALLOC(size) fv::io::stb_blocks::allocate(size)
#define STBI_REALLOC(given, size) fv::io::stb_blocks::reallocate(given, size)
#define STBI_FREE(given) fv::io::stb_blocks::release(given)
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace fv::io {

namespace {
// How each file begins
constexpr std::array<uint8_t, 5> kKtxIdentifier = {0xAB, 0x4B, 0x54, 0x58, 0x20};  // "«KTX ", KTX1 and KTX2 alike
constexpr std::array<uint8_t, 4> kPngSignature  = {0x89, 0x50, 0x4E, 0x47};
constexpr std::array<uint8_t, 2> kJpegSignature = {0xFF, 0xD8};
constexpr std::array<uint8_t, 4> kExrMagic      = {0x76, 0x2F, 0x31, 0x01};  // OpenEXR's
// RGBA8: what stb_image gives, four bytes a pixel
constexpr int       kRgbaChannels = 4;
constexpr std::byte kOpaque{0xFF};  // an 8-bit alpha's
// sRGB's transfer function (IEC 61966-2-1): the linear segment's slope and end, and the power curve's
constexpr float  kSrgbLinearSlope = 12.92f;
constexpr float  kSrgbLinearEnd   = 0.04045f;  // encoded; 0.0031308 decoded
constexpr float  kSrgbOffset      = 0.055f;
constexpr float  kSrgbGamma       = 2.4f;
constexpr float  kByteMax         = 255.0f;
constexpr size_t kByteValues      = 256;

bool startsWith(std::span<const std::byte> bytes, std::span<const uint8_t> prefix) {
  return bytes.size() >= prefix.size() && std::memcmp(bytes.data(), prefix.data(), prefix.size()) == 0;
}

DecodedImage failed(std::string why) {
  return {.image = {}, .error = std::move(why)};
}

uint8_t channelOf(nv_ktx::Swizzle swizzle) {
  switch(swizzle) {
    case nv_ktx::Swizzle::R:
      return 0;
    case nv_ktx::Swizzle::G:
      return 1;
    case nv_ktx::Swizzle::B:
      return 2;
    case nv_ktx::Swizzle::A:
      return 3;
    case nv_ktx::Swizzle::ZERO:
      return scene::Image::kZero;
    case nv_ktx::Swizzle::ONE:
      return scene::Image::kOne;
  }
  return 0;
}

// The four-channel form of a three-channel 8-bit format
std::optional<VkFormat> withAlpha(VkFormat format) {
  switch(format) {
    case VK_FORMAT_R8G8B8_UNORM:
      return VK_FORMAT_R8G8B8A8_UNORM;
    case VK_FORMAT_R8G8B8_SRGB:
      return VK_FORMAT_R8G8B8A8_SRGB;
    case VK_FORMAT_B8G8R8_UNORM:
      return VK_FORMAT_B8G8R8A8_UNORM;
    case VK_FORMAT_B8G8R8_SRGB:
      return VK_FORMAT_B8G8R8A8_SRGB;
    default:
      return std::nullopt;
  }
}

// Three bytes a texel as four, the fourth opaque
std::vector<std::byte> widened(const std::vector<std::byte>& level) {
  constexpr size_t       kNarrow = 3;
  std::vector<std::byte> out(level.size() / kNarrow * kRgbaChannels, kOpaque);
  for(size_t t = 0; t < level.size() / kNarrow; ++t)
    std::copy_n(level.begin() + t * kNarrow, kNarrow, out.begin() + t * kRgbaChannels);
  return out;
}

DecodedImage decodeKtx(std::span<const std::byte> bytes, bool srgb) {
  const char*   data = reinterpret_cast<const char*>(bytes.data());
  nv_ktx::Image ktx;
  if(const nv_ktx::ErrorWithText error = ktx.readHeaderFromMemory(data, bytes.size(), nv_ktx::ReadSettings{}))
    return failed("KTX: " + *error);
  if(ktx.mip0Depth > 1 || ktx.numFaces > 1 || ktx.numLayersPossibly0 > 1)
    return failed("a KTX volume, cube map or array, which a material can't read");
  if(ktx.format == VK_FORMAT_UNDEFINED)
    return failed("a KTX in a format it doesn't name");

  DecodedImage out;
  out.image.levels.resize(ktx.numMips);
  std::vector<nv_ktx::SubresourceTarget> targets(ktx.numMips);
  for(uint32_t level = 0; level < ktx.numMips; ++level) {
    out.image.levels[level].resize(ktx.getSubresourceLayout(level, 0, 0).uncompressedByteSize);
    targets[level] = {.data            = reinterpret_cast<char*>(out.image.levels[level].data()),
                      .capacityInBytes = out.image.levels[level].size()};
  }
  if(const nv_ktx::ErrorWithText error = ktx.readSubresourcesFromMemory(
         data, bytes.size(), nv_ktx::SubresourceRange{.firstMip = 0, .numMips = ktx.numMips}, targets.data()))
    return failed("KTX: " + *error);
  VkFormat format  = texture_formats::tryForceVkFormatTransferFunction(ktx.format, srgb);
  out.image.width  = ktx.mip0Width;
  out.image.height = std::max(ktx.mip0Height, 1u);  // a 1D image's height is 0: one row
  // three bytes a texel, which GPUs seldom sample: four, alpha opaque
  if(const std::optional<VkFormat> wide = withAlpha(format)) {
    for(std::vector<std::byte>& level : out.image.levels)
      level = widened(level);
    format = *wide;
  }
  out.image.format     = uint32_t(format);
  out.image.decodeSrgb = srgb && vkuFormatIsUNORM(format) && !vkuFormatIsSRGB(format);
  for(size_t c = 0; c < out.image.swizzle.size(); ++c)
    out.image.swizzle[c] = channelOf(ktx.swizzle[c]);
  return out;
}

// sRGB's decoding (IEC 61966-2-1), of `encoded` in 0 to 1
float decoded(float encoded) {
  return encoded <= kSrgbLinearEnd ? encoded / kSrgbLinearSlope :
                                     std::pow((encoded + kSrgbOffset) / (1.0f + kSrgbOffset), kSrgbGamma);
}

// The 8-bit sRGB values decoded, and where each rounds to the next: tables, rather than a power each
// time a level is made (a 4K image's chain takes some 100 million)
struct SrgbTables {
  std::array<float, kByteValues>     linear{};    // each byte's light
  std::array<float, kByteValues - 1> rounding{};  // rounding[b]: the least light that encodes to b + 1 or more

  SrgbTables() {
    for(size_t b = 0; b < linear.size(); ++b)
      linear[b] = decoded(float(b) / kByteMax);
    for(size_t b = 0; b < rounding.size(); ++b)
      rounding[b] = decoded((float(b) + 0.5f) / kByteMax);  // encoding is monotonic: so is this
  }
  uint8_t encoded(float light) const {
    return uint8_t(std::upper_bound(rounding.begin(), rounding.end(), light) - rounding.begin());
  }
};

const SrgbTables& srgbTables() {
  static const SrgbTables tables;
  return tables;
}

// Light in fixed point, of 16 bits: a dark byte's light is some 20 steps of it, so a mean of four
// rounds to the byte the float one does, but where it falls within a step of a rounding edge
constexpr uint32_t kFixedOne = 0xFFFF;

// The 8-bit sRGB values' light in fixed point, and the byte each fixed-point light encodes to: an
// even level's 2 x 2 box in integers, a lookup a channel rather than a search (in floats, with a
// search a channel, the levels were 70% of a scene's 4K JPEGs' decoding)
struct FixedSrgbTables {
  std::array<uint16_t, kByteValues> linear{};
  std::vector<uint8_t>              encoded = std::vector<uint8_t>(kFixedOne + 1);

  FixedSrgbTables() {
    const SrgbTables& tables = srgbTables();
    for(size_t b = 0; b < linear.size(); ++b)
      linear[b] = uint16_t(std::lround(tables.linear[b] * float(kFixedOne)));
    for(uint32_t v = 0; v <= kFixedOne; ++v)
      encoded[v] = tables.encoded(float(v) / float(kFixedOne));
  }
};

const FixedSrgbTables& fixedSrgbTables() {
  static const FixedSrgbTables tables;
  return tables;
}

// What a texel of the level below takes along one axis of `n` texels: the two above it, evenly; where
// `n` is odd, three, each by how much of it the texel covers (a box over the whole level, so the last
// row and column count too)
struct Taps {
  uint32_t             first = 0;
  uint32_t             count = 0;
  std::array<float, 3> weights{};
};

std::vector<Taps> tapsOf(uint32_t n) {
  const uint32_t    below = std::max(n / 2, 1u);
  std::vector<Taps> taps(below);
  for(uint32_t i = 0; i < below; ++i)
    if(n == 1)
      taps[i] = {.first = 0, .count = 1, .weights = {1.0f}};
    else if(n % 2 == 0)
      taps[i] = {.first = 2 * i, .count = 2, .weights = {0.5f, 0.5f}};
    else
      taps[i] = {.first   = 2 * i,
                 .count   = 3,
                 .weights = {float(below - i) / float(n), float(below) / float(n), float(i + 1) / float(n)}};
  return taps;
}

// The level below `above` (w x h RGBA8, both even): each texel the mean of the 2 x 2 above it, its
// colour's in linear light when `srgb` (alpha is linear); halved()'s, in integers
std::vector<std::byte> halvedEvenly(std::span<const std::byte> above, uint32_t w, uint32_t h, bool srgb) {
  constexpr uint32_t     kTexels = 4;  // in a 2 x 2: their sum's mean is (sum + 2) / 4, rounded
  const uint32_t         w2 = w / 2, h2 = h / 2;
  const FixedSrgbTables& fixed = fixedSrgbTables();
  std::vector<std::byte> out(size_t(w2) * h2 * kRgbaChannels);
  const size_t           row = size_t(w) * kRgbaChannels;
  const auto*            in  = reinterpret_cast<const uint8_t*>(above.data());
  auto*                  to  = reinterpret_cast<uint8_t*>(out.data());
  const int              lit = srgb ? kRgbaChannels - 1 : 0;  // the channels averaged in light
  for(uint32_t y = 0; y < h2; ++y) {
    const uint8_t* top    = in + size_t(2 * y) * row;
    const uint8_t* bottom = top + row;
    for(uint32_t x = 0; x < w2; ++x, top += 2 * kRgbaChannels, bottom += 2 * kRgbaChannels, to += kRgbaChannels) {
      for(int c = 0; c < lit; ++c) {
        const uint32_t sum = uint32_t(fixed.linear[top[c]]) + fixed.linear[top[c + kRgbaChannels]]
                             + fixed.linear[bottom[c]] + fixed.linear[bottom[c + kRgbaChannels]];
        to[c]              = fixed.encoded[(sum + kTexels / 2) / kTexels];
      }
      for(int c = lit; c < kRgbaChannels; ++c)
        to[c] = uint8_t((uint32_t(top[c]) + top[c + kRgbaChannels] + bottom[c] + bottom[c + kRgbaChannels] + kTexels / 2) / kTexels);
    }
  }
  return out;
}

// The level below `above` (w x h RGBA8), filtered by tapsOf each way: its colour in linear light when
// `srgb` (alpha is linear)
std::vector<std::byte> halved(std::span<const std::byte> above, uint32_t w, uint32_t h, bool srgb) {
  if(w % 2 == 0 && h % 2 == 0)
    return halvedEvenly(above, w, h, srgb);
  const std::vector<Taps> across = tapsOf(w), down = tapsOf(h);
  const auto              w2 = uint32_t(across.size()), h2 = uint32_t(down.size());
  const SrgbTables&       tables = srgbTables();
  std::vector<std::byte>  out(size_t(w2) * h2 * kRgbaChannels);
  const auto*             in = reinterpret_cast<const uint8_t*>(above.data());
  for(uint32_t y = 0; y < h2; ++y)
    for(uint32_t x = 0; x < w2; ++x)
      for(int c = 0; c < kRgbaChannels; ++c) {
        const bool colour = srgb && c < kRgbaChannels - 1;
        float      sum    = 0.0f;
        for(uint32_t dy = 0; dy < down[y].count; ++dy)
          for(uint32_t dx = 0; dx < across[x].count; ++dx) {
            const uint8_t v = in[(size_t(down[y].first + dy) * w + across[x].first + dx) * kRgbaChannels + c];
            sum += down[y].weights[dy] * across[x].weights[dx] * (colour ? tables.linear[v] : float(v));
          }
        out[(size_t(y) * w2 + x) * kRgbaChannels + c] =
            std::byte(colour ? tables.encoded(sum) : uint8_t(std::clamp(sum + 0.5f, 0.0f, kByteMax)));
      }
  return out;
}

// An RGBA8 image of `top`'s pixels (w x h), its levels from the largest no larger than `maxSize`
// down: those above it made from `top` and dropped, so `top` is copied only when it is kept; `owned`,
// when given, holds `top`, and is taken rather than copied
scene::Image levelsFrom(std::span<const std::byte> top, std::vector<std::byte>* owned, uint32_t w, uint32_t h, bool srgb, uint32_t maxSize) {
  scene::Image           image{.format = rgba8Format(srgb)};
  std::vector<std::byte> below;  // the level made last from those above it
  for(std::span<const std::byte> above = top; std::max(w, h) > maxSize && (w > 1 || h > 1); above = below) {
    below = halved(above, w, h, srgb);
    w = std::max(w / 2, 1u), h = std::max(h / 2, 1u);
  }
  image.width  = w;
  image.height = h;
  image.levels.push_back(!below.empty() ? std::move(below) :
                         owned          ? std::move(*owned) :
                                          std::vector<std::byte>(top.begin(), top.end()));
  makeLevels(image, srgb);
  return image;
}

DecodedImage decodeTiffImage(std::span<const std::byte> bytes, bool srgb, uint32_t maxSize) {
  auto pixels = decodeTiff(bytes);
  if(!pixels)
    return failed(std::format("TIFF: {}", pixels.error()));
  return {.image = levelsFrom(pixels->pixels, &pixels->pixels, pixels->width, pixels->height, srgb, maxSize)};
}

DecodedImage decodeStb(std::span<const std::byte> bytes, bool srgb, uint32_t maxSize) {
  int  width = 0, height = 0, channels = 0;
  auto pixels = std::unique_ptr<stbi_uc, decltype(&stbi_image_free)>(
      stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()), int(bytes.size()), &width, &height, &channels, kRgbaChannels),
      &stbi_image_free);
  if(!pixels)
    return failed(std::format("PNG or JPEG: {}", stbi_failure_reason()));

  const std::span<const std::byte> top(reinterpret_cast<const std::byte*>(pixels.get()), size_t(width) * size_t(height) * kRgbaChannels);
  return {.image = levelsFrom(top, nullptr, uint32_t(width), uint32_t(height), srgb, maxSize)};
}

// `image`'s levels from the largest no larger than `maxSize` (or its smallest) down
void keepUpTo(scene::Image& image, uint32_t maxSize) {
  size_t drop = 0;
  while(drop + 1 < image.levels.size() && std::max(image.width, image.height) > maxSize) {
    image.width  = std::max(image.width / 2, 1u);
    image.height = std::max(image.height / 2, 1u);
    ++drop;
  }
  image.levels.erase(image.levels.begin(), image.levels.begin() + std::ptrdiff_t(drop));
}
}  // namespace

void releaseDecodeScratch() {
  stb_blocks::t_kept.clear();
}

uint32_t rgba8Format(bool srgb) {
  return srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
}

void makeLevels(scene::Image& image, bool srgb) {
  image.levels.resize(std::min<size_t>(image.levels.size(), 1));
  if(image.levels.empty())
    return;
  for(uint32_t w = image.width, h = image.height; w > 1 || h > 1; w = std::max(w / 2, 1u), h = std::max(h / 2, 1u))
    image.levels.push_back(halved(image.levels.back(), w, h, srgb));
}

DecodedEnvironment decodeEnvironmentImage(std::span<const std::byte> bytes) {
  const auto  fail = [](std::string why) { return DecodedEnvironment{.image = {}, .error = std::move(why)}; };
  const auto* data = reinterpret_cast<const stbi_uc*>(bytes.data());
  const int   size = int(std::min<size_t>(bytes.size(), size_t(std::numeric_limits<int>::max())));
  if(startsWith(bytes, kExrMagic))
    return fail("OpenEXR isn't read yet: only Radiance HDR (.hdr)");
  if(!stbi_is_hdr_from_memory(data, size))
    return fail("it isn't a Radiance HDR image (.hdr)");
  int width = 0, height = 0, channels = 0;
  if(!stbi_info_from_memory(data, size, &width, &height, &channels))
    return fail(std::format("its header can't be read ({})", stbi_failure_reason()));
  if(uint32_t(width) > kMaxEnvironmentWidth)
    return fail(std::format("it is {} pixels wide, more than the {} the GPU takes", width, kMaxEnvironmentWidth));
  // one image at a time, on a thread that lives on: what its decoding kept is given back after it
  struct Released {
    ~Released() { releaseDecodeScratch(); }
  } released;
  std::unique_ptr<float, decltype(&stbi_image_free)> pixels(
      stbi_loadf_from_memory(data, size, &width, &height, &channels, kRgbaChannels), &stbi_image_free);
  if(!pixels)
    return fail(std::format("it can't be decoded ({})", stbi_failure_reason()));
  DecodedEnvironment out;
  out.image.width  = uint32_t(width);
  out.image.height = uint32_t(height);
  out.image.pixels.resize(size_t(width) * size_t(height));
  std::memcpy(out.image.pixels.data(), pixels.get(), std::span(out.image.pixels).size_bytes());
  return out;
}

DecodedEnvironment readEnvironmentImage(const std::filesystem::path& path) {
  const core::MappedFile file = core::MappedFile::open(path);
  if(!file.ok())
    return {.image = {}, .error = file.error()};
  DecodedEnvironment decoded = decodeEnvironmentImage(file.bytes());
  if(!decoded.ok())
    decoded.error = std::format("{}: {}", path.filename().string(), decoded.error);
  return decoded;
}

bool isDecodableImage(std::span<const std::byte> bytes) {
  return startsWith(bytes, kKtxIdentifier) || startsWith(bytes, kPngSignature) || startsWith(bytes, kJpegSignature)
         || isTiff(bytes);
}

DecodedImage decodeImage(std::span<const std::byte> bytes, bool srgb, uint32_t maxSize) {
  if(startsWith(bytes, kKtxIdentifier)) {
    DecodedImage decoded = decodeKtx(bytes, srgb);
    keepUpTo(decoded.image, maxSize);
    return decoded;
  }
  if(startsWith(bytes, kPngSignature) || startsWith(bytes, kJpegSignature))
    return decodeStb(bytes, srgb, maxSize);
  if(isTiff(bytes))
    return decodeTiffImage(bytes, srgb, maxSize);
  return failed("an image format the importer can't read (only KTX2, PNG, JPEG and TIFF)");
}

}  // namespace fv::io
