#include "engine/io/gltf_export.hpp"

#include "engine/core/cancel.hpp"
#include "engine/core/parallel.hpp"
#include "engine/io/image_write.hpp"
#include "engine/scene/strands.hpp"
#include "engine/scene/subdivision.hpp"

#include <basisu_gpu_texture.h>  // basis_universal's block decoders, compiled into basisu (nvimageformats')
#include <json.hpp>              // nlohmann's, from nvpro_core2's third_party
#include <vulkan/vulkan_core.h>  // scene::Image::format's values

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <expected>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <system_error>

namespace fv::io {

namespace {

using Json = nlohmann::json;

// A GLB: a 12-byte header, then chunks of an 8-byte header (length, type) and their data, the JSON's
// first, the binary's second, each 4-byte aligned
constexpr uint32_t kGlbMagic         = 0x46546C67;  // "glTF"
constexpr uint32_t kGlbVersion       = 2;
constexpr uint32_t kGlbJsonChunk     = 0x4E4F534A;  // "JSON"
constexpr uint32_t kGlbBinaryChunk   = 0x004E4942;  // "BIN\0"
constexpr size_t   kGlbHeaderBytes   = 12;
constexpr size_t   kGlbChunkHeader   = 8;
constexpr size_t   kGlbAlignment     = 4;
constexpr uint64_t kGlbMostBytes     = 0xFFFFFFFFull;  // its length is a 32-bit number
constexpr char     kJsonPadding      = ' ';
constexpr int      kFloat            = 5126;  // glTF's componentType values
constexpr int      kUnsignedShort    = 5123;
constexpr int      kUnsignedInt      = 5125;
constexpr int      kArrayBuffer      = 34962;  // a bufferView's target
constexpr int      kElementArray     = 34963;
constexpr int      kLinear           = 9729;  // a sampler's filters and wrap
constexpr int      kLinearMipLinear  = 9987;
constexpr int      kRepeat           = 10497;
constexpr size_t   kInfluencesPerSet = 4;  // a JOINTS_n's and WEIGHTS_n's VEC4
constexpr float    kDefaultIor       = 1.5f;
constexpr float    kDefaultCutoff    = 0.5f;
constexpr float    kCameraNear = 0.01f;  // metres: the view's camera's near plane, a hand's breadth short of a lens
constexpr float    kCameraFrameSide    = 1000.0f;  // pixels: any picture of the view's shape gives its frame
constexpr uint8_t  kOpaque             = 255;
constexpr char     kGenerator[]        = "Figure Viewer";
constexpr char     kPngMime[]          = "image/png";
constexpr char     kIesMime[]          = "application/x-ies-lm-63";
constexpr char     kLightsPunctual[]   = "KHR_lights_punctual";
constexpr char     kLightsIes[]        = "EXT_lights_ies";
constexpr char     kSpecular[]         = "KHR_materials_specular";
constexpr char     kIor[]              = "KHR_materials_ior";
constexpr char     kEmissiveStrength[] = "KHR_materials_emissive_strength";
constexpr char     kTextureTransform[] = "KHR_texture_transform";
constexpr char     kSpecular2[]        = "FV_materials_specular2";
constexpr char     kNodeVisibility[]   = "KHR_node_visibility";
// The file is written beside its path under this ending, and put in its place once whole
constexpr char kPartialEnding[] = ".partial";
// A block-compressed image's blocks: 4 x 4 texels, 8 bytes (BC1, BC4) or 16 (the rest)
constexpr uint32_t                             kBlockSide       = 4;
constexpr size_t                               kBlockTexels     = kBlockSide * kBlockSide;
constexpr size_t                               kHalfBlockBytes  = 8;
constexpr size_t                               kWholeBlockBytes = 16;
constexpr std::array<std::byte, kGlbAlignment> kZeros{};

Json vec(std::span<const float> values) {
  Json array = Json::array();
  for(const float v : values)
    array.push_back(v);
  return array;
}
Json vec3(const glm::vec3& v) {
  return Json::array({v.x, v.y, v.z});
}
Json matrix(const glm::mat4& m) {
  Json array = Json::array();
  for(int column = 0; column < 4; ++column)
    for(int row = 0; row < 4; ++row)
      array.push_back(m[column][row]);
  return array;
}

template <typename T>
std::span<const std::byte> bytesOf(std::span<const T> values) {
  return std::as_bytes(values);
}

// The binary chunk as it is put together: the pieces of it, each a buffer view, referenced where they
// lie (a flattened scene's vertices) or held here (what the export made: weights, images)
class Binary {
public:
  // `bytes` as a buffer view, 4-byte aligned; they must outlive the write
  int view(Json& gltf, std::span<const std::byte> bytes, std::optional<int> target = std::nullopt) {
    if(const size_t pad = (kGlbAlignment - m_size % kGlbAlignment) % kGlbAlignment; pad > 0) {
      m_pieces.push_back(std::span(kZeros).first(pad));
      m_size += pad;
    }
    Json view = {{"buffer", 0}, {"byteOffset", m_size}, {"byteLength", bytes.size()}};
    if(target)
      view["target"] = *target;
    m_pieces.push_back(bytes);
    m_size += bytes.size();
    gltf["bufferViews"].push_back(std::move(view));
    return int(gltf["bufferViews"].size()) - 1;
  }
  // `values`, held here until the write, as a buffer view
  template <typename T>
  int held(Json& gltf, std::vector<T> values, std::optional<int> target = std::nullopt) {
    const auto* begin = reinterpret_cast<const std::byte*>(values.data());
    m_held.emplace_back(begin, begin + values.size() * sizeof(T));
    return view(gltf, m_held.back(), target);
  }
  int held(Json& gltf, std::vector<std::byte> bytes) {
    m_held.push_back(std::move(bytes));
    return view(gltf, m_held.back());
  }
  // its length, padded
  uint64_t size() const { return (m_size + kGlbAlignment - 1) / kGlbAlignment * kGlbAlignment; }
  void     write(std::ostream& out) const {
    for(const std::span<const std::byte> piece : m_pieces)
      out.write(reinterpret_cast<const char*>(piece.data()), std::streamsize(piece.size()));
    out.write(reinterpret_cast<const char*>(kZeros.data()), std::streamsize(size() - m_size));
  }

private:
  std::vector<std::span<const std::byte>> m_pieces;
  std::deque<std::vector<std::byte>>      m_held;
  uint64_t                                m_size = 0;
};

// An accessor of `count` elements of `type` in buffer view `view`
int accessor(Json& gltf, int view, int componentType, size_t count, std::string_view type) {
  gltf["accessors"].push_back({{"bufferView", view}, {"componentType", componentType}, {"count", count}, {"type", type}});
  return int(gltf["accessors"].size()) - 1;
}

// --- skins

// A vertex's influences, its largest kMostInfluences, their weights adding up to one
struct Weights {
  std::array<uint16_t, kMostInfluences> joints{};
  std::array<float, kMostInfluences>    weights{};
};

// Joint-weight pairs gathered for one vertex, merged and cut to the largest kMostInfluences
class Gather {
public:
  void add(uint16_t joint, float weight) {
    if(!(weight > 0.0f))
      return;
    for(auto& [j, w] : m_pairs)
      if(j == joint) {
        w += weight;
        return;
      }
    m_pairs.emplace_back(joint, weight);
  }
  void add(const Weights& weights, float share) {
    for(size_t k = 0; k < kMostInfluences; ++k)
      add(weights.joints[k], weights.weights[k] * share);
  }
  // the largest, normalized; without any, all on the skin's first joint (as drawn: it stands where it is)
  Weights take() {
    Weights out;
    std::ranges::sort(m_pairs, [](const auto& a, const auto& b) { return a.second > b.second; });
    if(m_pairs.size() > kMostInfluences)
      m_pairs.resize(kMostInfluences);
    float sum = 0.0f;
    for(const auto& [j, w] : m_pairs)
      sum += w;
    if(!(sum > 0.0f))
      out.weights[0] = 1.0f;
    else
      for(size_t k = 0; k < m_pairs.size(); ++k) {
        out.joints[k]  = m_pairs[k].first;
        out.weights[k] = m_pairs[k].second / sum;
      }
    m_pairs.clear();
    return out;
  }

private:
  std::vector<std::pair<uint16_t, float>> m_pairs;
};

// A skinned vertex set's influences on the vertices it draws: its own; a subdivision's carried through
// its levels' sums from its cage's; a ribbon edge's its strand point's, a segment's middle its ends'
std::vector<Weights> drawnWeights(const scene::ModelVertices& set) {
  const size_t         count = set.vertices.positions.size();
  std::vector<Weights> own(count);
  Gather               gather;
  for(size_t v = 0; v < count; ++v) {
    for(const scene::Influences& influences : set.influences)
      for(glm::length_t k = 0; k < glm::vec4::length(); ++k)
        gather.add(influences.joints[v][k], influences.weights[v][k]);
    own[v] = gather.take();
  }
  if(const scene::Subdivision* subdivision = set.subdivision.get()) {
    std::vector<Weights> level = std::move(own);
    for(const scene::Subdivision::Stencils& stencils : subdivision->levels) {
      std::vector<Weights> next(stencils.rows());
      for(size_t r = 0; r < next.size(); ++r) {
        for(uint32_t k = stencils.rowStart[r]; k < stencils.rowStart[r + 1]; ++k)
          if(stencils.column[k] < level.size())
            gather.add(level[stencils.column[k]], std::max(stencils.weight[k], 0.0f));
        next[r] = gather.take();
      }
      level = std::move(next);
    }
    std::vector<Weights> drawn(subdivision->vertexOf.size());
    for(size_t d = 0; d < drawn.size(); ++d)
      drawn[d] = subdivision->vertexOf[d] < level.size() ? level[subdivision->vertexOf[d]] : Weights{.weights = {1.0f}};
    return drawn;
  }
  if(const scene::Strands* strands = set.strands.get()) {
    const size_t         points = strands->points.size();
    std::vector<Weights> drawn(strands->drawnCount());
    const auto           cageOf = [&](size_t point) -> const Weights& { return own[strands->points[point]]; };
    for(size_t c = 0; c < points && 2 * c + 1 < drawn.size(); ++c)
      drawn[2 * c] = drawn[2 * c + 1] = cageOf(c);
    // segment k's middle: strand i's segments start at start[i] - i
    for(size_t i = 0; i < strands->strandCount(); ++i)
      for(uint32_t p = strands->start[i]; p + 1 < strands->start[i + 1]; ++p) {
        const size_t k = p - i;  // its segment's place among them all
        if(2 * (points + k) + 1 >= drawn.size())
          continue;
        gather.add(cageOf(p), 0.5f);
        gather.add(cageOf(p + 1), 0.5f);
        drawn[2 * (points + k)] = drawn[2 * (points + k) + 1] = gather.take();
      }
    return drawn;
  }
  return own;
}

// --- images

// The block-compressed formats an export decodes (basis_universal's decoders), as 8-bit RGBA
enum class Blocks : uint8_t { None, Bc1Rgb, Bc1Rgba, Bc3, Bc4, Bc5, Bc7 };

Blocks blocksOf(VkFormat format) {
  switch(format) {
    case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
    case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
      return Blocks::Bc1Rgb;
    case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
    case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
      return Blocks::Bc1Rgba;
    case VK_FORMAT_BC3_UNORM_BLOCK:
    case VK_FORMAT_BC3_SRGB_BLOCK:
      return Blocks::Bc3;
    case VK_FORMAT_BC4_UNORM_BLOCK:
      return Blocks::Bc4;
    case VK_FORMAT_BC5_UNORM_BLOCK:
      return Blocks::Bc5;
    case VK_FORMAT_BC7_UNORM_BLOCK:
    case VK_FORMAT_BC7_SRGB_BLOCK:
      return Blocks::Bc7;
    default:
      return Blocks::None;
  }
}

// A block-compressed image's largest level decoded to 8-bit RGBA, each texel as the GPU reads it (a
// channel the format hasn't reads 0, its alpha 1)
std::expected<std::vector<uint8_t>, std::string> decodeBlocks(const scene::Image& image, Blocks blocks) {
  const uint32_t across = (image.width + kBlockSide - 1) / kBlockSide, down = (image.height + kBlockSide - 1) / kBlockSide;
  const size_t blockBytes =
      blocks == Blocks::Bc1Rgb || blocks == Blocks::Bc1Rgba || blocks == Blocks::Bc4 ? kHalfBlockBytes : kWholeBlockBytes;
  if(image.levels.empty() || image.levels[0].size() < size_t(across) * down * blockBytes)
    return std::unexpected("its blocks are missing");
  const auto*                                  in = reinterpret_cast<const uint8_t*>(image.levels[0].data());
  std::vector<uint8_t>                         rgba(size_t(image.width) * image.height * 4);
  std::array<basisu::color_rgba, kBlockTexels> texels;
  for(uint32_t by = 0; by < down; ++by)
    for(uint32_t bx = 0; bx < across; ++bx) {
      const uint8_t* block = in + (size_t(by) * across + bx) * blockBytes;
      texels.fill(basisu::color_rgba(0, 0, 0, kOpaque));
      switch(blocks) {
        case Blocks::Bc1Rgb:
          basisu::unpack_bc1(block, texels.data(), false);
          break;
        case Blocks::Bc1Rgba:
          basisu::unpack_bc1(block, texels.data(), true);
          break;
        case Blocks::Bc3:
          basisu::unpack_bc3(block, texels.data());
          break;
        case Blocks::Bc4:
          basisu::unpack_bc4(block, &texels[0].r, sizeof(basisu::color_rgba));
          break;
        case Blocks::Bc5:
          basisu::unpack_bc5(block, texels.data());
          break;
        case Blocks::Bc7:
          basisu::unpack_bc7(block, texels.data());
          break;
        case Blocks::None:
          break;
      }
      // the block's texels within the image: one at its right or bottom edge may stand past it
      for(uint32_t y = 0; y < kBlockSide && by * kBlockSide + y < image.height; ++y)
        for(uint32_t x = 0; x < kBlockSide && bx * kBlockSide + x < image.width; ++x) {
          const basisu::color_rgba& texel = texels[y * kBlockSide + x];
          uint8_t* out = &rgba[((size_t(by) * kBlockSide + y) * image.width + bx * kBlockSide + x) * 4];
          out[0]       = texel.r;
          out[1]       = texel.g;
          out[2]       = texel.b;
          out[3]       = texel.a;
        }
    }
  return rgba;
}

// An image's largest level as 8-bit RGBA, each texel as the GPU reads it before its swizzle: an 8-bit
// format's (a channel it hasn't reads 0, its alpha 1), or a block-compressed one's decoded. A float or
// a 16-bit format can't be.
std::expected<std::vector<uint8_t>, std::string> rgbaOf(const scene::Image& image) {
  if(const Blocks blocks = blocksOf(VkFormat(image.format)); blocks != Blocks::None)
    return decodeBlocks(image, blocks);
  uint32_t channels = 0;
  bool     bgra     = false;
  switch(VkFormat(image.format)) {
    case VK_FORMAT_R8_UNORM:
    case VK_FORMAT_R8_SRGB:
      channels = 1;
      break;
    case VK_FORMAT_R8G8_UNORM:
    case VK_FORMAT_R8G8_SRGB:
      channels = 2;
      break;
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_SRGB:
      bgra = true;
      [[fallthrough]];
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SRGB:
      channels = 4;
      break;
    default:
      return std::unexpected(
          std::format("its format ({}) is neither of 8-bit channels nor one of the BC blocks a "
                      "PNG can be made of",
                      image.format));
  }
  const size_t pixels = size_t(image.width) * image.height;
  if(image.levels.empty() || image.levels[0].size() < pixels * channels)
    return std::unexpected("its pixels are missing");
  const auto*          in = reinterpret_cast<const uint8_t*>(image.levels[0].data());
  std::vector<uint8_t> rgba(pixels * 4);
  for(size_t p = 0; p < pixels; ++p) {
    std::array<uint8_t, 4> texel = {0, 0, 0, kOpaque};
    for(uint32_t c = 0; c < channels; ++c)
      texel[c] = in[p * channels + c];
    if(bgra)
      std::swap(texel[0], texel[2]);
    std::memcpy(&rgba[p * 4], texel.data(), texel.size());
  }
  return rgba;
}

// An image's largest level as an 8-bit PNG, its swizzle applied: RGB when it is opaque throughout,
// else RGBA (rgbaOf's formats)
std::expected<std::vector<std::byte>, std::string> pngOf(const scene::Image& image) {
  auto read = rgbaOf(image);
  if(!read)
    return std::unexpected(read.error());
  const size_t          pixels = size_t(image.width) * image.height;
  std::vector<uint8_t>& rgba   = *read;
  bool                  opaque = true;
  for(size_t p = 0; p < pixels; ++p) {
    std::array<uint8_t, 4> texel;
    std::memcpy(texel.data(), &rgba[p * 4], texel.size());
    for(size_t c = 0; c < 4; ++c) {
      const uint8_t from = image.swizzle[c];
      rgba[p * 4 + c]    = from < 4 ? texel[from] : from == scene::Image::kOne ? kOpaque : 0;
    }
    opaque = opaque && rgba[p * 4 + 3] == kOpaque;
  }
  if(opaque)
    for(size_t p = 0; p < pixels; ++p)
      std::memmove(&rgba[p * 3], &rgba[p * 4], 3);
  const uint32_t written = opaque ? 3 : 4;
  EncodedImage   png     = encodePng(image.width, image.height, written, std::span(rgba).first(pixels * written));
  if(!png.ok())
    return std::unexpected(png.error);
  return std::move(png.bytes);
}

// Why a file of `bytes` isn't written
std::string tooLarge(uint64_t bytes) {
  return std::format("the scene comes to more than {:.1f} GB, past what a GLB can hold (4 GB)", double(bytes) / 1e9);
}

// What an image is called in the file: its source's file name
std::string imageName(const scene::Image& image) {
  const size_t slash = image.source.find_last_of("/\\");
  return slash == std::string::npos ? image.source : image.source.substr(slash + 1);
}

// --- the export

class Exporter {
public:
  Exporter(std::span<const ExportProp> props, std::stop_token stop)
      : m_props(props)
      , m_stop(std::move(stop)) {
    m_gltf["asset"]       = {{"version", "2.0"}, {"generator", kGenerator}};
    m_gltf["buffers"]     = Json::array();
    m_gltf["bufferViews"] = Json::array();
    m_gltf["accessors"]   = Json::array();
    m_gltf["nodes"]       = Json::array();
    m_gltf["scenes"]      = Json::array({Json::object({{"nodes", Json::array()}})});
    m_gltf["scene"]       = 0;
  }

  // Puts the file together in memory: its props, the camera, the images. What makes it too much for a
  // GLB stops it as soon as that is known: the geometry before the images are encoded, the images as
  // they are.
  // @return why it can't be written; empty once it can
  std::string run(const std::optional<ExportCamera>& camera) {
    m_drawn.resize(m_props.size());
    for(size_t i = 0; i < m_props.size(); ++i) {
      core::throwIfStopped(m_stop);
      if(m_props[i].model)
        addProp(i);
      else
        note(std::format("{} is left out: it is hidden, and wasn't read when the scene was opened", m_props[i].name));
    }
    if(camera)
      addCamera(*camera);
    if(m_binary.size() > kGlbMostBytes)
      return tooLarge(m_binary.size());
    if(std::string error = writeImages(); !error.empty())
      return error;
    finish();
    return {};
  }

  ExportResult result;

  // The GLB: its header, its JSON and its binary chunk, written beside `path` and put in its place once
  // whole, so a file there stays as it was when the write fails
  std::string write(const std::filesystem::path& path) const {
    std::string text = m_gltf.dump();
    text.resize((text.size() + kGlbAlignment - 1) / kGlbAlignment * kGlbAlignment, kJsonPadding);
    const uint64_t total = kGlbHeaderBytes + kGlbChunkHeader + text.size() + kGlbChunkHeader + m_binary.size();
    if(total > kGlbMostBytes)
      return tooLarge(total);
    std::filesystem::path partial = path;
    partial += kPartialEnding;
    std::ofstream out(partial, std::ios::binary | std::ios::trunc);
    if(!out.is_open())
      return std::format("it can't be written there ({})", std::generic_category().message(errno));
    const auto word = [&](uint32_t value) { out.write(reinterpret_cast<const char*>(&value), sizeof(value)); };
    word(kGlbMagic);
    word(kGlbVersion);
    word(uint32_t(total));
    word(uint32_t(text.size()));
    word(kGlbJsonChunk);
    out.write(text.data(), std::streamsize(text.size()));
    word(uint32_t(m_binary.size()));
    word(kGlbBinaryChunk);
    m_binary.write(out);
    out.close();
    std::error_code unremoved;
    if(out.fail()) {
      const std::string why = std::generic_category().message(errno);
      std::filesystem::remove(partial, unremoved);
      return std::format("it couldn't be written whole ({})", why);
    }
    std::error_code moved;
    std::filesystem::rename(partial, path, moved);
    if(moved) {
      std::filesystem::remove(partial, unremoved);
      return std::format("it couldn't take the place of the file there ({})", moved.message());
    }
    return {};
  }

private:
  // One prop: its node in the world, its model's nodes under it at their pose, its meshes (flattened at
  // its model's rest: a skin's bind pose), skins and lights
  void addProp(size_t index) {
    const ExportProp&   prop  = m_props[index];
    const scene::Model& model = *prop.model;
    scene::RenderScene& drawn = m_drawn[index];
    // a part on no skin is the same at any pose, its node placing it; a skinned one at rest is what its
    // skin's joints pose from their rest
    scene::flatten(model, {}, prop.toWorld, drawn, {.materials = prop.materials.get()});
    ++result.stats.props;

    // where each node stands at rest, as flatten put it: what each joint's inverse bind undoes
    std::vector<glm::mat4> rest(model.nodes.size());
    for(size_t n = 0; n < model.nodes.size(); ++n)
      rest[n] = (model.nodes[n].parent ? rest[*model.nodes[n].parent] : prop.toWorld) * model.nodes[n].local;
    const bool posed = prop.pose.size() == model.nodes.size();

    // the prop's node, and its model's nodes under it
    Json&      nodes    = m_gltf["nodes"];
    const auto propNode = int(nodes.size());
    Json       node     = {{"name", prop.name}};
    if(prop.toWorld != glm::mat4(1.0f))
      node["matrix"] = matrix(prop.toWorld);
    if(prop.hidden)
      node["extensions"][kNodeVisibility] = {{"visible", false}};
    nodes.push_back(std::move(node));
    m_gltf["scenes"][0]["nodes"].push_back(propNode);
    const auto base = int(nodes.size());
    for(size_t n = 0; n < model.nodes.size(); ++n) {
      Json            child = {{"name", model.nodes[n].name}};
      const glm::mat4 local = posed ? prop.pose[n] : model.nodes[n].local;
      if(local != glm::mat4(1.0f))
        child["matrix"] = matrix(local);
      nodes.push_back(std::move(child));
      const int parent = model.nodes[n].parent ? base + int(*model.nodes[n].parent) : propNode;
      nodes[size_t(parent)]["children"].push_back(base + int(n));
    }

    // materials and the images they read, numbered on from the props' before
    const auto materialBase = int(m_gltf.value("materials", Json::array()).size());
    for(const scene::Material& material : drawn.materials)
      addMaterial(material, drawn);
    result.stats.materials += drawn.materials.size();

    // the parts: an unskinned one at the nodes it is placed at, a skinned one once for its skin; those of
    // a worn item hidden apart, on nodes of their own written hidden
    const auto hiddenSet = [&](uint32_t part) {
      return std::ranges::binary_search(prop.hiddenSets, model.parts[part].vertices);
    };
    std::map<std::pair<uint32_t, bool>, std::vector<uint32_t>> unskinnedAt;  // by node, and hidden
    std::map<std::pair<uint32_t, bool>, std::vector<uint32_t>> skinnedBy;    // by skin, and hidden
    for(const scene::NodePlacement& placement : model.placements) {
      const std::optional<uint32_t> skin   = model.vertices[model.parts[placement.part].vertices].skin;
      const bool                    hidden = hiddenSet(placement.part);
      std::vector<uint32_t>&        into   = skin ? skinnedBy[{*skin, hidden}] : unskinnedAt[{placement.node, hidden}];
      if(std::ranges::find(into, placement.part) == into.end())
        into.push_back(placement.part);
      result.stats.triangles += model.parts[placement.part].triangleCount();
    }
    const auto hide = [](Json& hidden) { hidden["extensions"][kNodeVisibility] = {{"visible", false}}; };
    std::map<std::vector<uint32_t>, int> meshOf;
    for(const auto& [at, parts] : unskinnedAt) {
      const auto [placedAt, hidden] = at;
      auto [found, added]           = meshOf.try_emplace(parts, 0);
      if(added)
        found->second = addMesh(index, parts, materialBase, std::format("{} {}", prop.name, model.nodes[placedAt].name));
      if(!hidden) {
        nodes[size_t(base) + placedAt]["mesh"] = found->second;
        continue;
      }
      // what the scene hides of it: under its node, hidden
      Json held = {{"name", std::format("{} (hidden)", model.nodes[placedAt].name)}, {"mesh", found->second}};
      hide(held);
      nodes.push_back(std::move(held));
      nodes[size_t(base) + placedAt]["children"].push_back(int(nodes.size()) - 1);
    }
    for(const auto& [by, parts] : skinnedBy) {
      const auto [skin, hidden] = by;
      const int mesh            = addMesh(index, parts, materialBase, std::format("{} skin {}", prop.name, skin));
      const int gltfSkin        = addSkin(model.skins[skin], rest, base, std::format("{} skin {}", prop.name, skin));
      // at the scene's root, where its joints alone place it (glTF's rule): hidden with its prop
      Json skinned = {{"name", std::format("{} (skinned{})", prop.name, hidden ? ", hidden" : "")}, {"mesh", mesh}, {"skin", gltfSkin}};
      if(prop.hidden || hidden)
        hide(skinned);
      nodes.push_back(std::move(skinned));
      m_gltf["scenes"][0]["nodes"].push_back(int(nodes.size()) - 1);
    }

    // its lights, each on a node of its own under its node, shining down its -Z; a worn item's hidden
    // with it
    for(uint32_t l = 0; l < model.lights.size(); ++l) {
      const scene::NodeLight& light = model.lights[l];
      Json                    lit   = {{"name", std::format("{} light", model.nodes[light.node].name)}};
      if(std::ranges::binary_search(prop.hiddenLights, l))
        hide(lit);
      addLight(light.light, lit);
      nodes.push_back(std::move(lit));
      nodes[size_t(base) + light.node]["children"].push_back(int(nodes.size()) - 1);
      ++result.stats.lights;
    }

    // what glTF can't carry of it
    bool dualQuaternion = false, settles = false;
    for(const scene::ModelVertices& set : model.vertices) {
      dualQuaternion = dualQuaternion || std::ranges::any_of(set.dualQuaternion, [](float share) { return share > 0.0f; });
      settles = settles || (set.strands && set.strands->settles());
    }
    if(dualQuaternion)
      note(
          std::format("{}: glTF skins linearly, so where DAZ's dual quaternion blend keeps a bent joint's volume "
                      "here, it bends thinner in another tool",
                      prop.name));
    if(settles && prop.settleHair)
      note(std::format("{}: its dForce hair is written as it hangs before it settles", prop.name));
  }

  // A glTF mesh of `parts` of prop `index`'s flattened scene, a primitive each, their vertex sets'
  // accessors written once
  int addMesh(size_t index, const std::vector<uint32_t>& parts, int materialBase, const std::string& name) {
    const scene::RenderScene& drawn = m_drawn[index];
    Json                      mesh  = {{"name", name}, {"primitives", Json::array()}};
    for(const uint32_t p : parts) {
      const scene::Part& part      = drawn.parts[p];
      Json               primitive = {{"attributes", attributesOf(index, part.vertices)}, {"mode", 4}};
      const int indices     = accessor(m_gltf, m_binary.view(m_gltf, bytesOf(std::span(part.indices)), kElementArray),
                                       kUnsignedInt, part.indices.size(), "SCALAR");
      primitive["indices"]  = indices;
      primitive["material"] = materialBase + int(part.material);
      mesh["primitives"].push_back(std::move(primitive));
    }
    m_gltf["meshes"].push_back(std::move(mesh));
    return int(m_gltf["meshes"].size()) - 1;
  }

  // A vertex set's attributes: its positions (with their bounds), normals, texture coordinates and
  // tangents as drawn, and a skinned one's influences
  const Json& attributesOf(size_t index, uint32_t set) {
    const auto key = std::pair(index, set);
    if(const auto found = m_attributes.find(key); found != m_attributes.end())
      return found->second;
    const scene::Vertices&      vertices = m_drawn[index].vertices[set];
    const scene::ModelVertices& source   = m_props[index].model->vertices[set];
    Json                        out;
    const auto                  attribute = [&](const auto& values, std::string_view type) {
      using T = typename std::decay_t<decltype(values)>::value_type;
      return accessor(m_gltf, m_binary.view(m_gltf, bytesOf(std::span<const T>(values)), kArrayBuffer), kFloat, values.size(), type);
    };
    const int     positions = attribute(vertices.positions, "VEC3");
    scene::Bounds bounds;
    for(const glm::vec3& p : vertices.positions)
      bounds.add(p);
    m_gltf["accessors"][size_t(positions)]["min"] = vec3(bounds.min);
    m_gltf["accessors"][size_t(positions)]["max"] = vec3(bounds.max);
    out["POSITION"]                               = positions;
    if(vertices.normals.size() == vertices.positions.size())
      out["NORMAL"] = attribute(vertices.normals, "VEC3");
    if(vertices.texCoords.size() == vertices.positions.size())
      out["TEXCOORD_0"] = attribute(vertices.texCoords, "VEC2");
    if(vertices.tangents.size() == vertices.positions.size())
      out["TANGENT"] = attribute(vertices.tangents, "VEC4");
    if(source.skin) {
      const std::vector<Weights> weights = drawnWeights(source);
      size_t                     sets    = 1;
      for(const Weights& w : weights)
        while(sets * kInfluencesPerSet < kMostInfluences && w.weights[sets * kInfluencesPerSet] > 0.0f)
          ++sets;
      for(size_t s = 0; s < sets; ++s) {
        std::vector<glm::u16vec4> joints(weights.size());
        std::vector<glm::vec4>    shares(weights.size());
        for(size_t v = 0; v < weights.size(); ++v)
          for(glm::length_t k = 0; k < glm::length_t(kInfluencesPerSet); ++k) {
            joints[v][k] = weights[v].joints[s * kInfluencesPerSet + size_t(k)];
            shares[v][k] = weights[v].weights[s * kInfluencesPerSet + size_t(k)];
          }
        out[std::format("JOINTS_{}", s)] =
            accessor(m_gltf, m_binary.held(m_gltf, std::move(joints), kArrayBuffer), kUnsignedShort, weights.size(), "VEC4");
        out[std::format("WEIGHTS_{}", s)] =
            accessor(m_gltf, m_binary.held(m_gltf, std::move(shares), kArrayBuffer), kFloat, weights.size(), "VEC4");
      }
    }
    ++result.stats.meshes;
    return m_attributes[key] = std::move(out);
  }

  // A skin of the model's, its joints the nodes written from `base` on: its bind pose the model's rest,
  // each joint's inverse bind matrix the inverse of where it stands at rest (`rest`, in the world)
  int addSkin(const scene::Skin& skin, const std::vector<glm::mat4>& rest, int base, const std::string& name) {
    Json                   joints = Json::array();
    std::vector<glm::mat4> inverseBinds;
    bool                   flat = false;
    for(const uint32_t joint : skin.joints) {
      joints.push_back(base + int(joint));
      const glm::mat4& at = rest[joint];
      const bool       ok = std::abs(glm::determinant(glm::mat3(at))) > std::numeric_limits<float>::min();
      flat                = flat || !ok;
      inverseBinds.push_back(ok ? glm::inverse(at) : glm::mat4(1.0f));
    }
    if(flat)
      note(std::format("{}: a joint scaled to nothing keeps no bind", name));
    result.stats.joints += skin.joints.size();
    const size_t count = inverseBinds.size();
    const int    ibm   = accessor(m_gltf, m_binary.held(m_gltf, std::move(inverseBinds)), kFloat, count, "MAT4");
    m_gltf["skins"].push_back({{"name", name}, {"joints", std::move(joints)}, {"inverseBindMatrices", ibm}});
    return int(m_gltf["skins"].size()) - 1;
  }

  // A material as io::importGltf reads one back
  void addMaterial(const scene::Material& m, const scene::RenderScene& drawn) {
    Json pbr = {{"baseColorFactor", vec(std::span<const float>(&m.baseColor.x, 4))},
                {"metallicFactor", m.metallic},
                {"roughnessFactor", m.roughness}};
    if(const auto texture = textureInfo(m.baseColorTexture, drawn))
      pbr["baseColorTexture"] = *texture;
    if(const auto texture = textureInfo(m.metallicRoughnessTexture, drawn))
      pbr["metallicRoughnessTexture"] = *texture;
    Json out = {{"name", m.name}, {"pbrMetallicRoughness", std::move(pbr)}, {"doubleSided", !m.emitsFrontOnly}};
    if(auto texture = textureInfo(m.normalTexture, drawn)) {
      (*texture)["scale"]  = m.normalScale;
      out["normalTexture"] = *texture;
    }
    switch(m.alpha) {
      case scene::Material::Alpha::Opaque:
        break;
      case scene::Material::Alpha::Mask:
        out["alphaMode"] = "MASK";
        if(m.alphaCutoff != kDefaultCutoff)
          out["alphaCutoff"] = m.alphaCutoff;
        break;
      case scene::Material::Alpha::Blend:
        out["alphaMode"] = "BLEND";
        break;
    }
    // the emissive split as the importer joins it: factor times strength, the strength kept apart
    if(m.emits()) {
      float           strength = m.emissiveStrength > 0.0f ? m.emissiveStrength : 1.0f;
      const glm::vec3 factor   = m.emissive / strength;
      if(const float most = std::max({factor.x, factor.y, factor.z}); most > 1.0f)
        strength *= most;  // a factor is at most 1
      out["emissiveFactor"] = vec3(m.emissive / strength);
      if(strength != 1.0f)
        out["extensions"][kEmissiveStrength] = {{"emissiveStrength", strength}};
      if(m.emitsFrontOnly)
        out["extras"]["fvEmitsFrontOnly"] = true;
    }
    if(const auto texture = textureInfo(m.emissiveTexture, drawn))
      out["emissiveTexture"] = *texture;
    const auto specularTexture = textureInfo(m.specularTexture, drawn);
    const auto colorTexture    = textureInfo(m.specularColorTexture, drawn);
    if(m.specular != 1.0f || m.specularColor != glm::vec3(1.0f) || specularTexture || colorTexture) {
      Json specular = {{"specularFactor", m.specular}, {"specularColorFactor", vec3(m.specularColor)}};
      if(specularTexture)
        specular["specularTexture"] = *specularTexture;
      if(colorTexture)
        specular["specularColorTexture"] = *colorTexture;
      out["extensions"][kSpecular] = std::move(specular);
    }
    if(m.ior != kDefaultIor)
      out["extensions"][kIor] = {{"ior", m.ior}};
    const auto weightTexture    = textureInfo(m.specular2Texture, drawn);
    const auto roughnessTexture = textureInfo(m.specular2RoughnessTexture, drawn);
    if(m.specular2 > 0.0f || weightTexture || roughnessTexture) {
      Json second = {{"specular2Factor", m.specular2}, {"specular2RoughnessFactor", m.specular2Roughness}};
      if(weightTexture)
        second["specular2Texture"] = *weightTexture;
      if(roughnessTexture)
        second["specular2RoughnessTexture"] = *roughnessTexture;
      out["extensions"][kSpecular2] = std::move(second);
    }
    if(m.film)
      out["extras"]["fvFilm"] = true;
    if(m.woven)
      out["extras"]["fvWoven"] = true;
    m_gltf["materials"].push_back(std::move(out));
  }

  // A material's texture slot: its image's texture, its coordinates moved as KHR_texture_transform
  // moves them; none without an image
  std::optional<Json> textureInfo(const scene::TextureRef& ref, const scene::RenderScene& drawn) {
    if(!ref.image || *ref.image >= drawn.images.size() || !drawn.images[*ref.image])
      return std::nullopt;
    const std::shared_ptr<const scene::Image>& image = drawn.images[*ref.image];
    auto [found, added]                              = m_textureOf.try_emplace(image.get(), int(m_images.size()));
    if(added)
      m_images.push_back(image);
    Json info = {{"index", found->second}};
    if(ref.offset != glm::vec2(0.0f) || ref.scale != glm::vec2(1.0f) || ref.rotation != 0.0f) {
      info["extensions"][kTextureTransform] = {{"offset", Json::array({ref.offset.x, ref.offset.y})},
                                               {"scale", Json::array({ref.scale.x, ref.scale.y})},
                                               {"rotation", ref.rotation}};
    }
    return info;
  }

  // A light on `node`: a photometric web's as EXT_lights_ies with its file, the rest as
  // KHR_lights_punctual, its size as extras.radius (the old renderer's)
  void addLight(const scene::Light& light, Json& node) {
    using Type = scene::Light::Type;
    if(light.profile && !light.profile->file.empty() && light.type != Type::Directional) {
      auto [found, added] = m_profileOf.try_emplace(light.profile.get(), int(m_profiles.size()));
      if(added)
        m_profiles.push_back(light.profile);
      node["extensions"][kLightsIes] = {{"light", found->second}, {"multiplier", light.intensity}, {"color", vec3(light.color)}};
      if(light.type == Type::Spot)
        note(std::format("{}: a spot with a photometric web is written as EXT_lights_ies, a point: its cone is left out",
                         node["name"].get<std::string>()));
      return;
    }
    if(light.profile)
      note(std::format("{}: its photometric web has no file to write, so it shines evenly", node["name"].get<std::string>()));
    Json out = {{"type", light.type == Type::Directional ? "directional" :
                         light.type == Type::Spot        ? "spot" :
                                                           "point"},
                {"color", vec3(light.color)},
                {"intensity", light.intensity}};
    if(light.type == Type::Spot)
      out["spot"] = {{"innerConeAngle", light.innerCone}, {"outerConeAngle", light.outerCone}};
    // a directional light's size is its disk's angle, which the reader takes as a sun's radius in km
    const double radius = light.type == Type::Directional ? std::tan(double(light.size)) * scene::Light::kSunDistanceKm :
                                                            double(light.size);
    if(radius > 0.0)
      out["extras"]["radius"] = radius;
    m_gltf["extensions"][kLightsPunctual]["lights"].push_back(std::move(out));
    node["extensions"][kLightsPunctual] = {{"light", int(m_gltf["extensions"][kLightsPunctual]["lights"].size()) - 1}};
  }

  // The view as a perspective camera, at the scene's root
  void addCamera(const ExportCamera& camera) {
    const float aspect = camera.aspect > 0.0f ? camera.aspect : 1.0f;
    const scene::RayFrame ray = scene::rayFrame(camera.view, {}, uint32_t(kCameraFrameSide * aspect), uint32_t(kCameraFrameSide));
    glm::mat4 at(1.0f);
    at[0]            = glm::vec4(glm::normalize(ray.right), 0.0f);
    at[1]            = glm::vec4(glm::normalize(ray.up), 0.0f);
    at[2]            = glm::vec4(-glm::normalize(ray.forward), 0.0f);
    at[3]            = glm::vec4(ray.eye, 1.0f);
    const float yfov = 2.0f * std::atan(glm::length(ray.up) / glm::length(ray.forward));
    m_gltf["cameras"].push_back({{"name", "View"},
                                 {"type", "perspective"},
                                 {"perspective", {{"yfov", yfov}, {"aspectRatio", aspect}, {"znear", kCameraNear}}}});
    m_gltf["nodes"].push_back({{"name", "View"}, {"camera", int(m_gltf["cameras"].size()) - 1}, {"matrix", matrix(at)}});
    m_gltf["scenes"][0]["nodes"].push_back(int(m_gltf["nodes"].size()) - 1);
  }

  // Every image the materials read as a PNG in the file, made a few at a time on the pool; one that
  // can't be is left out, the textures that read it with it. Their bytes are counted as they are made:
  // once the file would be past a GLB's, no more are.
  // @return why the file can't be written; empty once they are in it
  std::string writeImages() {
    std::vector<std::expected<std::vector<std::byte>, std::string>> encoded(m_images.size());
    std::atomic<uint64_t>                                           bytes = m_binary.size();
    std::atomic<bool>                                               over  = false;
    core::parallelFor(m_images.size(), kMostImagesEncodedAtOnce, [&](size_t i) {
      core::throwIfStopped(m_stop);
      if(over.load(std::memory_order_relaxed))
        return;
      encoded[i] = pngOf(*m_images[i]);
      if(encoded[i] && bytes.fetch_add(encoded[i]->size()) + encoded[i]->size() > kGlbMostBytes) {
        over       = true;
        encoded[i] = std::unexpected(std::string());  // its bytes go now
      }
    });
    core::throwIfStopped(m_stop);
    if(over)
      return tooLarge(bytes);
    m_gltf["samplers"] =
        Json::array({{{"magFilter", kLinear}, {"minFilter", kLinearMipLinear}, {"wrapS", kRepeat}, {"wrapT", kRepeat}}});
    std::vector<std::optional<int>> textureOf(m_images.size());
    for(size_t i = 0; i < m_images.size(); ++i) {
      if(!encoded[i]) {
        note(std::format("the image {} is left out: {}", m_images[i]->source, encoded[i].error()));
        continue;
      }
      const int view = m_binary.held(m_gltf, std::move(*encoded[i]));
      m_gltf["images"].push_back({{"name", imageName(*m_images[i])}, {"mimeType", kPngMime}, {"bufferView", view}});
      m_gltf["textures"].push_back({{"source", int(m_gltf["images"].size()) - 1}, {"sampler", 0}});
      textureOf[i] = int(m_gltf["textures"].size()) - 1;
      ++result.stats.images;
    }
    // the slots wrote each image's place among m_images: now its texture's, or none
    if(!m_gltf.contains("materials"))
      return {};
    for(Json& material : m_gltf["materials"]) {
      const auto retarget = [&](Json& holder, const char* key) {
        if(!holder.contains(key))
          return;
        const auto image = holder[key]["index"].get<size_t>();
        if(textureOf[image])
          holder[key]["index"] = *textureOf[image];
        else
          holder.erase(key);
      };
      retarget(material["pbrMetallicRoughness"], "baseColorTexture");
      retarget(material["pbrMetallicRoughness"], "metallicRoughnessTexture");
      retarget(material, "normalTexture");
      retarget(material, "emissiveTexture");
      if(material.contains("extensions")) {
        Json& extensions = material["extensions"];
        if(extensions.contains(kSpecular)) {
          retarget(extensions[kSpecular], "specularTexture");
          retarget(extensions[kSpecular], "specularColorTexture");
        }
        if(extensions.contains(kSpecular2)) {
          retarget(extensions[kSpecular2], "specular2Texture");
          retarget(extensions[kSpecular2], "specular2RoughnessTexture");
        }
      }
    }
    return {};
  }

  // The photometric webs, the buffer, and the extensions used
  void finish() {
    for(const auto& profile : m_profiles) {
      const int view = m_binary.view(m_gltf, profile->file);
      m_gltf["extensions"][kLightsIes]["lights"].push_back({{"name", profile->name}, {"mimeType", kIesMime}, {"bufferView", view}});
    }
    m_gltf["buffers"].push_back({{"byteLength", m_binary.size()}});
    // every extension a material, a texture slot, a node or the root names
    std::set<std::string> used;
    const auto            gather = [&](const Json& value, const auto& self) -> void {
      if(value.is_object()) {
        for(const auto& [key, member] : value.items()) {
          if(key == "extensions" && member.is_object())
            for(const auto& [name, extension] : member.items())
              used.insert(name);
          self(member, self);
        }
      } else if(value.is_array())
        for(const Json& member : value)
          self(member, self);
    };
    for(const char* key : {"materials", "nodes"})
      if(m_gltf.contains(key))
        gather(m_gltf[key], gather);
    if(m_gltf.contains("extensions"))
      for(const auto& [name, extension] : m_gltf["extensions"].items())
        used.insert(name);
    if(!used.empty())
      m_gltf["extensionsUsed"] = Json(used);
  }

  void note(std::string text) { result.notes.push_back(std::move(text)); }

  std::span<const ExportProp>                             m_props;
  std::stop_token                                         m_stop;
  Json                                                    m_gltf;
  Binary                                                  m_binary;
  std::vector<scene::RenderScene>                         m_drawn;  // each prop flattened: what the buffer views read
  std::map<std::pair<size_t, uint32_t>, Json>             m_attributes;  // each prop's vertex set's, written once
  std::vector<std::shared_ptr<const scene::Image>>        m_images;     // the images the materials read, in their order
  std::map<const scene::Image*, int>                      m_textureOf;  // each one's place among them
  std::vector<std::shared_ptr<const scene::LightProfile>> m_profiles;   // the webs the lights read
  std::map<const scene::LightProfile*, int>               m_profileOf;
};

}  // namespace

ExportStats exportStats(std::span<const ExportProp> props) {
  ExportStats                   stats;
  std::set<const scene::Image*> images;
  for(const ExportProp& prop : props) {
    if(!prop.model)
      continue;
    const scene::Model& model = *prop.model;
    ++stats.props;
    stats.meshes += model.vertices.size();
    for(const scene::NodePlacement& placement : model.placements)
      stats.triangles += model.parts[placement.part].triangleCount();
    const std::vector<scene::Material>& materials = prop.materials ? prop.materials->materials : model.materials;
    const auto&                         readable  = prop.materials ? prop.materials->images : model.images;
    stats.materials += materials.size();
    for(const scene::Material& material : materials)
      for(const scene::TextureRef* texture : material.textures())
        if(texture->image && *texture->image < readable.size())
          images.insert(readable[*texture->image].get());
    for(const scene::Skin& skin : model.skins)
      stats.joints += skin.joints.size();
    stats.lights += model.lights.size();
  }
  stats.images = images.size();
  return stats;
}

ExportResult exportGlb(std::span<const ExportProp>        props,
                       const std::filesystem::path&       path,
                       const std::optional<ExportCamera>& camera,
                       std::stop_token                    stop) {
  Exporter exporter(props, stop);
  for(const ExportProp& prop : props)
    if(prop.model)
      if(std::string problem = prop.model->firstProblem(); !problem.empty())
        return {.error = std::format("{} can't be written: {}", prop.name, problem)};
  if(std::ranges::none_of(props, [](const ExportProp& prop) { return prop.model != nullptr; }))
    return {.error = "there is nothing to export"};
  std::string error = exporter.run(camera);
  core::throwIfStopped(stop);
  ExportResult result = std::move(exporter.result);
  if(error.empty())
    error = exporter.write(path);
  if(!error.empty())
    return {.error = std::move(error), .notes = std::move(result.notes), .stats = result.stats};
  std::error_code size;
  result.bytes = std::filesystem::file_size(path, size);
  return result;
}

}  // namespace fv::io
