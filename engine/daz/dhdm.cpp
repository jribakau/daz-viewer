#include "engine/daz/dhdm.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <format>

namespace fv::daz {

namespace {
constexpr uint32_t kMagic = 0xd0d0d0d0u;
constexpr uint32_t kOne   = 0x3f800000u;  // 1.0f's bits
// the levels whose edits hold their index in one byte, the high byte of the 16 bits
constexpr uint32_t kByteIndexLevels = 4;
constexpr int      kIndexBits       = 16;
constexpr int      kBitsALevel      = 2;
constexpr uint32_t kCornerMask      = 3;
constexpr int      kBitsAByte       = 8;
// an edit's bytes: three floats about its index, a byte of it and one after it below level 4, a
// byte, two of it and one more from there
constexpr size_t kByteIndexEdit = 3 * sizeof(float) + 2, kShortIndexEdit = 3 * sizeof(float) + 4;
// a quad's corners: each face of level 1 and further has four children
constexpr uint32_t kQuad = 4;

static_assert(std::endian::native == std::endian::little, "a .dhdm is little-endian, read as it lies");

// Reads little-endian values off the front of a span
struct Reader {
  std::span<const std::byte> bytes;
  size_t                     at = 0;

  bool has(size_t n) const { return bytes.size() - at >= n; }
  template <class T>
  T read() {
    T value{};
    std::memcpy(&value, bytes.data() + at, sizeof(T));
    at += sizeof(T);
    return value;
  }
};
}  // namespace

std::expected<HdMorph, std::string> readDhdm(std::span<const std::byte> bytes, uint32_t mostLevels) {
  Reader     r{bytes};
  const auto ends = [](std::string_view inside) {
    return std::unexpected(std::format("its HD detail ends inside {}", inside));
  };
  if(!r.has(4 * sizeof(uint32_t)))
    return ends("its header");
  const uint32_t magic = r.read<uint32_t>(), levels = r.read<uint32_t>(), one = r.read<uint32_t>(), again = r.read<uint32_t>();
  if(magic != kMagic || one != kOne || again != levels)
    return std::unexpected("it isn't an HD morph's detail (.dhdm)");
  if(levels > kMostHdLevels)
    return std::unexpected(std::format("its HD detail states {} levels", levels));
  HdMorph out;
  for(uint32_t level = 1; level <= levels && level <= mostLevels; ++level) {
    if(!r.has(4 * sizeof(uint32_t)))
      return ends("a level's header");
    const uint32_t faces = r.read<uint32_t>(), number = r.read<uint32_t>(), count = r.read<uint32_t>(),
                   size = r.read<uint32_t>();
    if(number != level)
      return std::unexpected("its HD detail's levels are out of order");
    if(level > 1 && faces != out.faceCount)
      return std::unexpected("its HD detail's levels state different cages");
    out.faceCount = faces;
    if(!r.has(size))
      return ends("a level");
    Reader               edits{bytes.subspan(r.at, size)};
    std::vector<HdEdit>& into = out.levels.emplace_back();
    r.at += size;
    into.reserve(std::min<size_t>(count, size / kByteIndexEdit));  // the count is the file's: no more than its level holds
    const int shift = kIndexBits - kBitsALevel * int(level);
    while(into.size() < count) {
      if(!edits.has(2 * sizeof(uint32_t)))
        return ends("a face's edits");
      const uint32_t face = edits.read<uint32_t>(), n = edits.read<uint32_t>();
      for(uint32_t i = 0; i < n && into.size() < count; ++i) {
        if(!edits.has(level < kByteIndexLevels ? kByteIndexEdit : kShortIndexEdit))
          return ends("an edit");
        HdEdit   edit{.face = face};
        uint32_t index = 0;
        edit.offset.x  = edits.read<float>();
        if(level < kByteIndexLevels) {
          index = uint32_t(edits.read<uint8_t>()) << kBitsAByte;
          edits.read<uint8_t>();
        } else {
          edits.read<uint8_t>();
          index = edits.read<uint16_t>();
          edits.read<uint8_t>();
        }
        edit.offset.y = edits.read<float>();
        edit.offset.z = edits.read<float>();
        edit.sub      = index >> shift;
        edit.corner   = uint8_t((index >> (shift - kBitsALevel)) & kCornerMask);
        into.push_back(edit);
      }
    }
  }
  return out;
}

size_t addDetail(scene::Subdivision& subdivision, const PolygonMesh& cage, const HdMorph& morph, float scale) {
  const size_t faces = cage.polygonCount();
  // a frame a cage face corner: the face's first, second and last corners, the corner's own and the one before
  if(subdivision.frames.empty())
    for(size_t f = 0; f < faces; ++f) {
      const uint32_t s = cage.polygonStart[f], n = cage.polygonStart[f + 1] - s;
      for(uint32_t i = 0; i < n; ++i)
        subdivision.frames.push_back({cage.corners[s], cage.corners[s + (n > 1 ? 1 : 0)], cage.corners[s + n - 1],
                                      cage.corners[s + i], cage.corners[s + (i > 0 ? i - 1 : n - 1)]});
    }
  const size_t finest = subdivision.levels.size();
  if(subdivision.detail.size() < std::min(finest, morph.levels.size()))
    subdivision.detail.resize(std::min(finest, morph.levels.size()));
  size_t dropped = 0;
  for(size_t k = 0; k < morph.levels.size(); ++k) {
    if(k >= finest) {
      dropped += morph.levels[k].size();
      continue;
    }
    const uint32_t              level = uint32_t(k) + 1;
    const uint32_t              per  = 1u << (kBitsALevel * (level - 1));  // a level-1 face's descendants at this level
    scene::Subdivision::Detail& into = subdivision.detail[k];
    for(const HdEdit& edit : morph.levels[k]) {
      if(edit.face >= faces || edit.corner >= kQuad) {
        ++dropped;
        continue;
      }
      const uint32_t first = cage.polygonStart[edit.face], size = cage.polygonStart[edit.face + 1] - first;
      if(edit.sub >= size * per) {
        ++dropped;
        continue;
      }
      // the level's face, numbered as OpenSubdiv numbers it: a face's children are consecutive, child j
      // at corner j, so face g's are 4g to 4g + 3 from level 1 on; then the vertex at its corner,
      // followed down to the finest quads (a vertex keeps its number from level to level)
      uint64_t g = uint64_t(first) * per + edit.sub;
      for(size_t d = level; d < finest; ++d)
        g = g * kQuad + edit.corner;
      if(g >= subdivision.quads.size()) {
        ++dropped;
        continue;
      }
      into.vertex.push_back(subdivision.quads[g][edit.corner]);
      into.frame.push_back(first + edit.sub / per);
      into.offset.push_back(edit.offset * scale);
    }
  }
  return dropped;
}

}  // namespace fv::daz
