#include "engine/io/tiff.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <format>
#include <limits>
#include <optional>
#include <unordered_map>

namespace fv::io {

namespace {
// TIFF 6.0's facts: its byte order marks and magic number, the tags read, and their values
constexpr std::array<uint8_t, 2> kLittle = {'I', 'I'}, kBig = {'M', 'M'};
constexpr uint16_t               kMagic = 42;
constexpr uint16_t kWidth = 256, kHeight = 257, kBitsPerSample = 258, kCompression = 259, kPhotometric = 262,
                   kStripOffsets = 273, kSamplesPerPixel = 277, kRowsPerStrip = 278, kStripByteCounts = 279,
                   kPlanarConfiguration = 284, kPredictor = 317, kTileWidth = 322, kTileLength = 323,
                   kTileOffsets = 324, kTileByteCounts = 325, kSampleFormat = 339;
constexpr uint32_t kUncompressed = 1, kLzw = 5, kDeflate = 8, kOldDeflate = 32946, kPackBits = 32773;
constexpr uint32_t kWhiteIsZero = 0, kBlackIsZero = 1, kRgb = 2;
constexpr uint32_t kChunky = 1, kNoPredictor = 1, kHorizontal = 2, kFloatSamples = 3;
// a field's types read (others name nothing an image needs) and their sizes, and an entry's bytes:
// its value is in its last four when it fits there
constexpr uint16_t kByteField = 1, kShortField = 3, kLongField = 4;
constexpr size_t   kEntryBytes = 12, kInlineBytes = 4, kHeaderBytes = 8;
// LZW's codes, its codes' first and widest widths, and how many codes its table holds
constexpr uint32_t kClear = 256, kEndOfInformation = 257, kFirstCode = 258, kFirstWidth = 9, kWidestCode = 12;
constexpr size_t   kTableSize = size_t(1) << kWidestCode;
// a PackBits header byte that does nothing
constexpr int8_t kPackBitsNothing = -128;
// the most pixels read: a 16k square; larger is a damaged size, or more than a material wants
constexpr uint64_t kMostPixels = uint64_t(1) << 28;
constexpr size_t   kRgba       = 4;
constexpr float    kByteMax    = 255.0f;
constexpr int      kHighByte   = 8;

// Numbers read in a file's byte order
struct Reader {
  std::span<const std::byte> bytes;
  bool                       big = false;

  bool has(size_t at, size_t n) const { return at <= bytes.size() && bytes.size() - at >= n; }
  template <class T>
  T read(size_t at) const {
    T value{};
    std::memcpy(&value, bytes.data() + at, sizeof(T));
    return big ? std::byteswap(value) : value;
  }
};

using Fields = std::unordered_map<uint16_t, std::vector<uint32_t>>;

// The first directory's fields of the types an image's are, each value as a number
std::expected<Fields, std::string> readFields(const Reader& r) {
  const auto at = size_t(r.read<uint32_t>(kInlineBytes));
  if(!r.has(at, sizeof(uint16_t)))
    return std::unexpected("its directory is past its end");
  const uint16_t count = r.read<uint16_t>(at);
  if(!r.has(at + sizeof(uint16_t), size_t(count) * kEntryBytes))
    return std::unexpected("its directory runs past its end");
  Fields fields;
  for(size_t i = 0; i < count; ++i) {
    const size_t   entry = at + sizeof(uint16_t) + i * kEntryBytes;
    const uint16_t tag = r.read<uint16_t>(entry), type = r.read<uint16_t>(entry + 2);
    const uint32_t n    = r.read<uint32_t>(entry + 4);
    const size_t   size = type == kByteField ? 1 : type == kShortField ? 2 : type == kLongField ? 4 : 0;
    if(size == 0)
      continue;
    const size_t where = size * n <= kInlineBytes ? entry + 8 : size_t(r.read<uint32_t>(entry + 8));
    if(!r.has(where, size * size_t(n)))
      return std::unexpected(std::format("its field {} is past its end", tag));
    std::vector<uint32_t>& values = fields[tag];
    values.resize(n);
    for(size_t k = 0; k < n; ++k)
      values[k] = size == 1 ? uint32_t(r.bytes[where + k]) :
                  size == 2 ? r.read<uint16_t>(where + 2 * k) :
                              r.read<uint32_t>(where + 4 * k);
  }
  return fields;
}

// TIFF's LZW (MSB first codes, the width growing a code early): what `in` holds, up to `size` bytes
std::expected<std::vector<uint8_t>, std::string> unLzw(std::span<const std::byte> in, size_t size) {
  std::array<uint16_t, kTableSize> prefix{}, length{};
  std::array<uint8_t, kTableSize>  suffix{}, first{};
  for(uint32_t c = 0; c < kClear; ++c) {
    suffix[c] = first[c] = uint8_t(c);
    length[c]            = 1;
  }
  std::vector<uint8_t> out;
  out.reserve(size);
  uint64_t   held     = 0;  // bits read in, not yet taken
  uint32_t   heldBits = 0, width = kFirstWidth, next = kFirstCode;
  size_t     at   = 0;
  int64_t    prev = -1;
  const auto emit = [&](uint32_t code) {
    const size_t base = out.size();
    out.resize(base + length[code]);
    for(size_t i = length[code]; i > 0; --i, code = prefix[code])
      out[base + i - 1] = suffix[code];
  };
  const auto add = [&](uint32_t before, uint8_t c) {
    if(next >= kTableSize)
      return;
    prefix[next] = uint16_t(before);
    suffix[next] = c;
    first[next]  = first[before];
    length[next] = uint16_t(length[before] + 1);
    ++next;
  };
  while(out.size() < size) {
    while(heldBits < width && at < in.size()) {
      held = held << 8 | uint8_t(in[at++]);
      heldBits += 8;
    }
    if(heldBits < width)
      break;  // the data ends without its end code
    const auto code = uint32_t(held >> (heldBits - width)) & ((1u << width) - 1);
    heldBits -= width;
    if(code == kEndOfInformation)
      break;
    if(code == kClear) {
      next  = kFirstCode;
      width = kFirstWidth;
      prev  = -1;
      continue;
    }
    if(prev < 0) {
      if(code >= kClear)
        return std::unexpected("its LZW data starts with a code it hasn't made");
      emit(code);
    } else if(code < next) {
      emit(code);
      add(uint32_t(prev), first[code]);
    } else if(code == next) {
      add(uint32_t(prev), first[size_t(prev)]);
      emit(code);
    } else
      return std::unexpected("its LZW data has a code it hasn't made");
    prev = code;
    if(next >= (1u << width) - 1 && width < kWidestCode)
      ++width;
  }
  out.resize(size);
  return out;
}

// PackBits: runs of bytes as they are, and bytes repeated
std::vector<uint8_t> unPackBits(std::span<const std::byte> in, size_t size) {
  std::vector<uint8_t> out;
  out.reserve(size);
  for(size_t at = 0; at < in.size() && out.size() < size;) {
    const auto n = int8_t(in[at++]);
    if(n >= 0) {
      for(int k = 0; k <= n && at < in.size(); ++k)
        out.push_back(uint8_t(in[at++]));
    } else if(n != kPackBitsNothing && at < in.size()) {
      out.insert(out.end(), size_t(1 - n), uint8_t(in[at++]));
    }
  }
  out.resize(size);
  return out;
}

// One strip's or tile's bytes, `size` of them, as its compression has them
std::expected<std::vector<uint8_t>, std::string> unpack(uint32_t compression, std::span<const std::byte> in, size_t size) {
  switch(compression) {
    case kUncompressed: {
      if(in.size() < size)
        return std::unexpected("a strip of it ends early");
      const auto* from = reinterpret_cast<const uint8_t*>(in.data());
      return std::vector<uint8_t>(from, from + size);
    }
    case kLzw:
      return unLzw(in, size);
    case kDeflate:
    case kOldDeflate: {
      if(size > std::numeric_limits<uLongf>::max())
        return std::unexpected("a strip or tile of it is too large to inflate at once");
      std::vector<uint8_t> out(size);
      uLongf               made = uLongf(size);
      const int result = uncompress(out.data(), &made, reinterpret_cast<const Bytef*>(in.data()), uLong(in.size()));
      if(result != Z_OK && result != Z_BUF_ERROR)
        return std::unexpected(std::format("its Deflate data can't be inflated ({})", result));
      return out;
    }
    case kPackBits:
      return unPackBits(in, size);
    default:
      return std::unexpected(std::format("its compression ({}) isn't read: only none, LZW, Deflate and PackBits", compression));
  }
}

// What one image of the file is, from its fields
struct Layout {
  uint32_t width = 0, height = 0, samples = 1, bits = 8, compression = kUncompressed, photometric = kRgb, predictor = kNoPredictor;
  bool                  floats     = false;
  bool                  tiled      = false;
  uint32_t              chunkWidth = 0, chunkHeight = 0;  // a strip's or a tile's
  std::vector<uint32_t> offsets, counts;
};

std::expected<Layout, std::string> layoutOf(const Fields& fields) {
  const auto one = [&](uint16_t tag, uint32_t fallback) {
    const auto found = fields.find(tag);
    return found == fields.end() || found->second.empty() ? fallback : found->second.front();
  };
  Layout l{.width       = one(kWidth, 0),
           .height      = one(kHeight, 0),
           .samples     = one(kSamplesPerPixel, 1),
           .bits        = one(kBitsPerSample, 1),
           .compression = one(kCompression, kUncompressed),
           .photometric = one(kPhotometric, kBlackIsZero),
           .predictor   = one(kPredictor, kNoPredictor),
           .floats      = one(kSampleFormat, 1) == kFloatSamples,
           .tiled       = fields.contains(kTileOffsets)};
  if(l.width == 0 || l.height == 0 || uint64_t(l.width) * l.height > kMostPixels)
    return std::unexpected(std::format("it is {} by {} pixels", l.width, l.height));
  if(l.compression != kUncompressed && l.compression != kLzw && l.compression != kDeflate
     && l.compression != kOldDeflate && l.compression != kPackBits)
    return std::unexpected(std::format("its compression ({}) isn't read: only none, LZW, Deflate and PackBits", l.compression));
  if(one(kPlanarConfiguration, kChunky) != kChunky)
    return std::unexpected("its samples are in planes, which aren't read");
  if(l.photometric != kWhiteIsZero && l.photometric != kBlackIsZero && l.photometric != kRgb)
    return std::unexpected(std::format("its colour (photometric {}) isn't read: only grey and RGB", l.photometric));
  const uint32_t least = l.photometric == kRgb ? 3 : 1;
  if(l.samples < least || l.samples > least + 1)
    return std::unexpected(std::format("it has {} samples a pixel", l.samples));
  if(!(l.bits == 8 || l.bits == 16 || (l.bits == 32 && l.floats)) || (l.floats && l.bits != 32))
    return std::unexpected(std::format("its {}-bit {} samples aren't read", l.bits, l.floats ? "float" : "integer"));
  if(l.predictor != kNoPredictor && !(l.predictor == kHorizontal && !l.floats))
    return std::unexpected(std::format("its predictor ({}) isn't read", l.predictor));
  const auto list = [&](uint16_t tag) {
    const auto found = fields.find(tag);
    return found == fields.end() ? std::vector<uint32_t>() : found->second;
  };
  if(l.tiled) {
    l.chunkWidth  = one(kTileWidth, 0);
    l.chunkHeight = one(kTileLength, 0);
    l.offsets     = list(kTileOffsets);
    l.counts      = list(kTileByteCounts);
  } else {
    l.chunkWidth  = l.width;
    l.chunkHeight = std::min(one(kRowsPerStrip, l.height), l.height);
    l.offsets     = list(kStripOffsets);
    l.counts      = list(kStripByteCounts);
  }
  if(l.chunkWidth == 0 || l.chunkHeight == 0)
    return std::unexpected("its strips or tiles have no size");
  // a tile may reach past the image, but holds no more than an image may: one larger is damage, and
  // its bytes could pass what a size holds
  if(uint64_t(l.chunkWidth) * l.chunkHeight > kMostPixels)
    return std::unexpected(std::format("its tiles are {} by {} pixels", l.chunkWidth, l.chunkHeight));
  const size_t across = (l.width + l.chunkWidth - 1) / l.chunkWidth, down = (l.height + l.chunkHeight - 1) / l.chunkHeight;
  if(l.offsets.size() < across * down || l.counts.size() < l.offsets.size())
    return std::unexpected("it lists fewer strips or tiles than it has");
  return l;
}

// A chunk's samples in this machine's byte order, then the horizontal predictor undone: each a row's
// sample the difference from the one a pixel before it
void prepare(std::vector<uint8_t>& chunk, const Layout& l, bool big) {
  if(big && l.bits == 16)
    for(size_t i = 0; i + 1 < chunk.size(); i += 2)
      std::swap(chunk[i], chunk[i + 1]);
  if(big && l.bits == 32)
    for(size_t i = 0; i + 3 < chunk.size(); i += 4) {
      std::swap(chunk[i], chunk[i + 3]);
      std::swap(chunk[i + 1], chunk[i + 2]);
    }
  if(l.predictor != kHorizontal)
    return;
  const size_t rowSamples = size_t(l.chunkWidth) * l.samples;
  if(l.bits == 8)
    for(size_t row = 0; row + rowSamples <= chunk.size(); row += rowSamples)
      for(size_t i = l.samples; i < rowSamples; ++i)
        chunk[row + i] = uint8_t(chunk[row + i] + chunk[row + i - l.samples]);
  else
    for(size_t row = 0; row + rowSamples * 2 <= chunk.size(); row += rowSamples * 2)
      for(size_t i = l.samples; i < rowSamples; ++i) {
        uint16_t value = 0, before = 0;
        std::memcpy(&value, &chunk[row + 2 * i], 2);
        std::memcpy(&before, &chunk[row + 2 * (i - l.samples)], 2);
        value = uint16_t(value + before);
        std::memcpy(&chunk[row + 2 * i], &value, 2);
      }
}

// Sample `i` of a prepared chunk as a byte
uint8_t byteOf(const std::vector<uint8_t>& chunk, size_t i, const Layout& l) {
  if(l.bits == 8)
    return chunk[i];
  if(l.bits == 16) {
    uint16_t value = 0;
    std::memcpy(&value, &chunk[2 * i], 2);
    return uint8_t(value >> kHighByte);
  }
  float value = 0.0f;
  std::memcpy(&value, &chunk[4 * i], 4);
  return uint8_t(std::clamp(value, 0.0f, 1.0f) * kByteMax + 0.5f);
}
}  // namespace

bool isTiff(std::span<const std::byte> bytes) {
  if(bytes.size() < kHeaderBytes)
    return false;
  const bool little = uint8_t(bytes[0]) == kLittle[0] && uint8_t(bytes[1]) == kLittle[1];
  const bool big    = uint8_t(bytes[0]) == kBig[0] && uint8_t(bytes[1]) == kBig[1];
  return (little || big) && Reader{bytes, big}.read<uint16_t>(2) == kMagic;
}

std::expected<Rgba8Pixels, std::string> decodeTiff(std::span<const std::byte> bytes) {
  if(!isTiff(bytes))
    return std::unexpected("it isn't a TIFF");
  const Reader r{bytes, uint8_t(bytes[0]) == kBig[0]};
  const auto   fields = readFields(r);
  if(!fields)
    return std::unexpected(fields.error());
  const auto layout = layoutOf(*fields);
  if(!layout)
    return std::unexpected(layout.error());
  const Layout& l = *layout;

  Rgba8Pixels out{.width = l.width, .height = l.height, .pixels = std::vector<std::byte>(size_t(l.width) * l.height * kRgba)};
  const size_t sampleBytes = l.bits / 8, pixelSamples = l.samples;
  const size_t across = (l.width + l.chunkWidth - 1) / l.chunkWidth;
  for(size_t c = 0; c < l.offsets.size() && c < (l.height + l.chunkHeight - 1) / l.chunkHeight * across; ++c) {
    const uint32_t x0 = uint32_t(c % across) * l.chunkWidth, y0 = uint32_t(c / across) * l.chunkHeight;
    // a strip holds only the rows left; a tile is whole however far it reaches past the image
    const uint32_t rows = l.tiled ? l.chunkHeight : std::min(l.chunkHeight, l.height - y0);
    const size_t   size = size_t(l.chunkWidth) * rows * pixelSamples * sampleBytes;
    if(!r.has(l.offsets[c], l.counts[c]))
      return std::unexpected("a strip or tile of it is past its end");
    auto chunk = unpack(l.compression, bytes.subspan(l.offsets[c], l.counts[c]), size);
    if(!chunk)
      return std::unexpected(chunk.error());
    prepare(*chunk, l, r.big);
    for(uint32_t y = 0; y < rows && y0 + y < l.height; ++y)
      for(uint32_t x = 0; x < l.chunkWidth && x0 + x < l.width; ++x) {
        const size_t first = (size_t(y) * l.chunkWidth + x) * pixelSamples;
        std::byte*   to    = &out.pixels[(size_t(y0 + y) * l.width + x0 + x) * kRgba];
        if(l.photometric == kRgb) {
          for(size_t k = 0; k < 3; ++k)
            to[k] = std::byte(byteOf(*chunk, first + k, l));
          to[3] = std::byte(l.samples > 3 ? byteOf(*chunk, first + 3, l) : uint8_t(kByteMax));
        } else {
          uint8_t grey = byteOf(*chunk, first, l);
          if(l.photometric == kWhiteIsZero)
            grey = uint8_t(kByteMax - grey);
          to[0] = to[1] = to[2] = std::byte(grey);
          to[3]                 = std::byte(l.samples > 1 ? byteOf(*chunk, first + 1, l) : uint8_t(kByteMax));
        }
      }
  }
  return out;
}

}  // namespace fv::io
