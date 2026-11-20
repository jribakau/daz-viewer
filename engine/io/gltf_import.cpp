#include "engine/io/gltf_import.hpp"

#include "engine/core/mapped_file.hpp"
#include "engine/core/parallel.hpp"

#include <fastgltf/core.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <fastgltf/tools.hpp>

#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_precision.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <map>
#include <numeric>
#include <optional>
#include <string_view>
#include <tuple>

namespace fv::io {

using scene::Material;
using scene::Part;
using scene::Scene;
using scene::Vertices;

namespace {

// Compressed geometry needs a decoder the importer doesn't have yet
constexpr std::array<std::string_view, 3> kUndecodedExtensions = {
    "KHR_draco_mesh_compression",
    "EXT_meshopt_compression",
    "KHR_meshopt_compression",
};
// How deep a node hierarchy may go. The walk that places the parts recurses once a level, so this
// bounds its stack; a DAZ figure's deepest node is 19 levels down (the port test scene).
constexpr size_t kMaxNodeDepth = 256;
// A vertex whose skin weights add up to less than this has none: it stays where the file put it.
// A plain weighted sum (the old renderer's) would collapse it onto its mesh's origin instead.
constexpr float kMinWeightSum = 1e-6f;
// A joint whose matrix's 3x3 part has a determinant smaller than this (a joint scaled to nothing)
// has no inverse to turn normals with: it doesn't turn its vertices' normals at all
constexpr float kMinJointDeterminant = 1e-12f;
// What fastgltf parses: what's drawn, and the skins that pose it
constexpr fastgltf::Category kParsed = fastgltf::Category::OnlyRenderable | fastgltf::Category::Skins;

// A GLB is a 12-byte header, then chunks of an 8-byte header (length, type) and their data: the JSON
// chunk first, the binary chunk (if there is one) second.
constexpr uint32_t kGlbMagic            = 0x46546C67;  // "glTF"
constexpr uint32_t kGlbBinaryChunkType  = 0x004E4942;  // "BIN\0"
constexpr size_t   kGlbHeaderBytes      = 12;
constexpr size_t   kGlbChunkHeaderBytes = 8;
// The id fastgltf's CustomBuffer gets for the GLB binary chunk
constexpr fastgltf::CustomBufferId kGlbChunkId = 1;

fastgltf::Extensions everyExtension() {
  fastgltf::Extensions all = fastgltf::Extensions::None;
  for(const auto& [name, extension] : fastgltf::extensionStrings)
    all |= extension;
  return all;
}

std::string describe(fastgltf::Error error) {
  return std::format("{} ({})", fastgltf::getErrorMessage(error), fastgltf::getErrorName(error));
}

uint32_t readU32(std::span<const std::byte> bytes, size_t offset) {
  uint32_t value = 0;
  std::memcpy(&value, bytes.data() + offset, sizeof(value));
  return value;
}

/// Where a GLB's binary chunk data lies in the file: empty for a .gltf, or a GLB without one
std::span<const std::byte> glbBinaryChunk(std::span<const std::byte> file) {
  if(file.size() < kGlbHeaderBytes + kGlbChunkHeaderBytes || readU32(file, 0) != kGlbMagic)
    return {};
  const uint64_t header = kGlbHeaderBytes + kGlbChunkHeaderBytes + uint64_t(readU32(file, kGlbHeaderBytes));
  if(header + kGlbChunkHeaderBytes > file.size() || readU32(file, size_t(header) + 4) != kGlbBinaryChunkType)
    return {};
  const size_t start = size_t(header) + kGlbChunkHeaderBytes;
  return file.subspan(start, std::min<size_t>(readU32(file, size_t(header)), file.size() - start));
}

/// fastgltf's view of the mapped file, copying nothing it doesn't have to: the JSON is parsed where it
/// lies when simdjson's padding fits, and the binary chunk is "read" onto itself (ChunkClaim).
class MappedData final : public fastgltf::GltfDataGetter {
public:
  explicit MappedData(std::span<const std::byte> bytes)
      : m_bytes(bytes) {}

  void read(void* destination, std::size_t count) override {
    count = std::min(count, m_bytes.size() - m_offset);
    if(count > 0 && destination != here())
      std::memcpy(destination, here(), count);
    m_offset += count;
  }

  std::span<std::byte> read(std::size_t count, std::size_t padding) override {
    count                  = std::min(count, m_bytes.size() - m_offset);
    const std::byte* start = here();
    m_offset += count;
    // simdjson may read up to `padding` bytes past the end: in place only if the file goes on that far
    if(m_bytes.size() - m_offset >= padding)
      return {const_cast<std::byte*>(start), count};
    m_padded.assign(count + padding, std::byte{0});
    std::memcpy(m_padded.data(), start, count);
    return {m_padded.data(), count};
  }

  void        reset() override { m_offset = 0; }
  std::size_t bytesRead() override { return m_offset; }
  std::size_t totalSize() override { return m_bytes.size(); }

  const std::byte* here() const { return m_bytes.data() + m_offset; }

private:
  std::span<const std::byte> m_bytes;
  size_t                     m_offset = 0;
  std::vector<std::byte>     m_padded;
};

/// The parser's buffer allocation hook. fastgltf asks it for memory for the GLB binary chunk before
/// anything else, having read the file up to the chunk's start: it gets the chunk itself, so the read
/// copies nothing and only the pages parts are read from come in from disk (textures stay out).
/// Anything else (a data URI) gets nullptr, and fastgltf allocates that itself.
struct ChunkClaim {
  const MappedData*          data = nullptr;
  std::span<const std::byte> chunk;
  bool                       claimed = false;

  static fastgltf::BufferInfo claim(uint64_t size, void* user) {
    auto& self = *static_cast<ChunkClaim*>(user);
    if(!self.claimed && !self.chunk.empty() && self.data->here() == self.chunk.data() && size <= self.chunk.size()) {
      self.claimed = true;
      return {.mappedMemory = const_cast<std::byte*>(self.chunk.data()), .customId = kGlbChunkId};
    }
    return {.mappedMemory = nullptr, .customId = 0};
  }
};

/// Every buffer's bytes, wherever they are: the GLB chunk and external files mapped, data URIs as
/// fastgltf decoded them.
class BufferBytes {
public:
  std::string resolve(const fastgltf::Asset& asset, std::span<const std::byte> glbChunk, const std::filesystem::path& folder) {
    using Bytes = std::span<const std::byte>;
    for(size_t i = 0; i < asset.buffers.size(); ++i) {
      const fastgltf::Buffer& buffer = asset.buffers[i];
      std::string             error;
      const Bytes             bytes = std::visit(
          fastgltf::visitor{
              [&](const fastgltf::sources::CustomBuffer& custom) -> Bytes {
                if(custom.id != kGlbChunkId)
                  error = "an unknown custom buffer";
                return custom.id == kGlbChunkId ? glbChunk : Bytes{};
              },
              [](const fastgltf::sources::Array& array) -> Bytes {
                return {array.bytes.data(), array.bytes.size_bytes()};
              },
              [](const fastgltf::sources::Vector& vector) -> Bytes { return {vector.bytes.data(), vector.bytes.size()}; },
              [](const fastgltf::sources::ByteView& view) -> Bytes { return view.bytes; },
              [&](const fastgltf::sources::URI& uri) -> Bytes {
                if(!uri.uri->isLocalPath()) {
                  error = std::format("{} isn't a local file", uri.uri->string());
                  return {};
                }
                const core::MappedFile& file = m_files.emplace_back(core::MappedFile::open(folder / uri.uri->fspath()));
                if(!file.ok())
                  error = file.error();
                else if(uri.fileByteOffset > file.bytes().size())
                  error = std::format("it starts past the end of {}", uri.uri->string());
                return error.empty() ? file.bytes().subspan(uri.fileByteOffset) : Bytes{};
              },
              [&](const auto&) -> Bytes {
                error = "no data";
                return {};
              },
          },
          buffer.data);
      if(error.empty() && bytes.size() < buffer.byteLength)
        error = std::format("{} bytes where it says {}", bytes.size(), buffer.byteLength);
      if(!error.empty())
        return std::format("buffer {}: {}", i, error);
      m_buffers.push_back(bytes);
    }
    return {};
  }

  /// A buffer view's bytes: fastgltf::validate has checked that each lies within its buffer, and
  /// resolve() that each buffer is as long as it says
  std::span<const std::byte> view(const fastgltf::Asset& asset, size_t index) const {
    const fastgltf::BufferView& view = asset.bufferViews[index];
    return m_buffers[view.bufferIndex].subspan(view.byteOffset, view.byteLength);
  }

private:
  std::vector<std::span<const std::byte>> m_buffers;
  std::vector<core::MappedFile>           m_files;  // moving one keeps its mapping where it is
};

glm::mat4 localTransform(const fastgltf::Node& node) {
  if(const auto* m = std::get_if<fastgltf::math::fmat4x4>(&node.transform)) {
    glm::mat4 transform(1.0f);
    for(int column = 0; column < 4; ++column)
      for(int row = 0; row < 4; ++row)
        transform[column][row] = (*m)[size_t(column)][size_t(row)];
    return transform;
  }
  const auto&     trs = std::get<fastgltf::TRS>(node.transform);
  const glm::quat rotation(trs.rotation.w(), trs.rotation.x(), trs.rotation.y(), trs.rotation.z());
  return glm::translate(glm::mat4(1.0f), glm::vec3(trs.translation[0], trs.translation[1], trs.translation[2]))
         * glm::mat4_cast(rotation) * glm::scale(glm::mat4(1.0f), glm::vec3(trs.scale[0], trs.scale[1], trs.scale[2]));
}

/// The name of a primitive's attribute in set `n` ("JOINTS_0", ...)
std::string attributeOfSet(std::string_view name, size_t n) {
  return std::format("{}_{}", name, n);
}

/// A skin as its joints stand: each joint's matrix takes a vertex from the mesh's bind space to the
/// world, as the joint has moved since the bind
struct Pose {
  std::vector<glm::mat4> joints;
  std::vector<glm::mat3> normals;  // each joint's inverse transpose, which keeps normals perpendicular
};

/// Turns the asset into the scene in two passes: walking the nodes decides which primitives become
/// parts, the vertex sets they index and where they are placed; then the vertex sets (posed, if
/// skinned) and the parts' triangles are read, all of them at once.
class Importer {
public:
  Importer(const fastgltf::Asset& asset, const BufferBytes& buffers, Scene& scene)
      : m_asset(asset)
      , m_buffers(buffers)
      , m_scene(scene) {}

  std::string run() {
    for(const fastgltf::Material& material : m_asset.materials) {
      const auto& pbr = material.pbrData;
      m_scene.materials.push_back({.name      = std::string(std::string_view(material.name)),
                                   .baseColor = glm::vec4(pbr.baseColorFactor[0], pbr.baseColorFactor[1],
                                                          pbr.baseColorFactor[2], pbr.baseColorFactor[3]),
                                   .metallic  = pbr.metallicFactor,
                                   .roughness = pbr.roughnessFactor});
    }
    if(std::string error = placeNodes(); !error.empty())
      return error;
    for(const size_t root : roots())
      visit(root);
    if(std::string error = poseSkins(); !error.empty())
      return error;

    prefetchGeometry();
    m_scene.vertices.resize(m_vertexSets.size());
    m_scene.parts.resize(m_sources.size());
    // every vertex set, then every part's triangles: none of them touches another's
    const size_t             jobs = m_vertexSets.size() + m_sources.size();
    std::vector<std::string> errors(jobs);
    core::parallelFor(jobs, core::backgroundThreads(), [&](size_t job) {
      errors[job] = job < m_vertexSets.size() ? readVertices(job) : readPart(job - m_vertexSets.size());
    });
    for(std::string& error : errors)
      if(!error.empty())
        return std::move(error);
    return {};
  }

private:
  // What a vertex set is made of: the accessors it reads and the skin that poses it. Primitives alike
  // in all of these share one set, as a glTF mesh's primitives usually share its vertex arrays.
  struct Attributes {
    std::optional<size_t>                  skin;
    std::optional<size_t>                  positions;
    std::optional<size_t>                  normals;
    std::vector<std::pair<size_t, size_t>> influences;  // each JOINTS_n and WEIGHTS_n, skinned only

    auto operator<=>(const Attributes&) const = default;
  };
  // A vertex set, and the primitive first met that reads it (for errors)
  struct VertexSet {
    Attributes attributes;
    size_t     mesh      = 0;
    size_t     primitive = 0;
  };
  // Where a part comes from
  struct Source {
    size_t   mesh      = 0;
    size_t   primitive = 0;
    uint32_t material  = 0;
    uint32_t vertices  = 0;  // its vertex set

    const fastgltf::Primitive& in(const fastgltf::Asset& asset) const {
      return asset.meshes[mesh].primitives[primitive];
    }
  };

  // Every node's world transform, from the hierarchy rather than the scene's walk: a skin's joints
  // needn't be among the nodes drawn. A node with two parents, or in a cycle, is refused.
  std::string placeNodes() {
    const size_t count = m_asset.nodes.size();
    m_parents.assign(count, std::nullopt);
    for(size_t i = 0; i < count; ++i)
      for(const size_t child : m_asset.nodes[i].children) {
        if(child >= count)
          return std::format("node {} has a child {} that doesn't exist", i, child);
        if(m_parents[child])
          return std::format("node {} has two parents, {} and {}", child, *m_parents[child], i);
        m_parents[child] = i;
      }

    enum class State : uint8_t { Unplaced, InChain, Placed };
    m_world.assign(count, glm::mat4(1.0f));
    std::vector<State>  state(count, State::Unplaced);
    std::vector<size_t> depth(count, 0);
    std::vector<size_t> chain;  // a node and those of its ancestors not yet placed, the node first
    for(size_t i = 0; i < count; ++i) {
      chain.clear();
      for(std::optional<size_t> at = i; at && state[*at] != State::Placed; at = m_parents[*at]) {
        if(state[*at] == State::InChain)
          return std::format("node {} is its own ancestor", *at);
        state[*at] = State::InChain;
        chain.push_back(*at);
      }
      for(auto node = chain.rbegin(); node != chain.rend(); ++node) {
        const std::optional<size_t> parent = m_parents[*node];
        const glm::mat4             local  = localTransform(m_asset.nodes[*node]);
        m_world[*node]                     = parent ? m_world[*parent] * local : local;
        depth[*node]                       = parent ? depth[*parent] + 1 : 0;
        if(depth[*node] > kMaxNodeDepth)
          return std::format("the node hierarchy is deeper than {}", kMaxNodeDepth);
        state[*node] = State::Placed;
      }
    }
    return {};
  }

  // The nodes drawn from: the default scene's (fastgltf::validate has checked they exist), or every
  // node without a parent when the file has no scenes
  std::vector<size_t> roots() const {
    if(!m_asset.scenes.empty()) {
      const size_t scene = std::min(m_asset.defaultScene.value_or(0), m_asset.scenes.size() - 1);
      return {m_asset.scenes[scene].nodeIndices.begin(), m_asset.scenes[scene].nodeIndices.end()};
    }
    std::vector<size_t> roots;
    for(size_t i = 0; i < m_parents.size(); ++i)
      if(!m_parents[i])
        roots.push_back(i);
    return roots;
  }

  // Places the node's primitives and its children's. A node KHR_node_visibility hides is skipped with
  // everything below it. A skinned primitive is posed into the world (glTF has a skin ignore its mesh
  // node's transform), so it is placed as it is.
  void visit(size_t nodeIndex) {
    const fastgltf::Node& node = m_asset.nodes[nodeIndex];
    if(!node.visible)
      return;
    if(node.meshIndex) {
      const fastgltf::Mesh& mesh = m_asset.meshes[*node.meshIndex];
      for(size_t p = 0; p < mesh.primitives.size(); ++p)
        if(const auto part = partOf(*node.meshIndex, p, node.skinIndex))
          m_scene.placements.push_back({.part = *part, .toWorld = node.skinIndex ? glm::mat4(1.0f) : m_world[nodeIndex]});
    }
    for(const size_t child : node.children)
      visit(child);
  }

  // The part a mesh's primitive becomes under a skin (or none), decided the first time the two are
  // met; nullopt for a primitive that isn't triangles (skipped)
  std::optional<uint32_t> partOf(size_t meshIndex, size_t primitiveIndex, std::optional<size_t> skin) {
    const auto key = PartKey{meshIndex, primitiveIndex, skin ? *skin + 1 : 0};
    if(auto found = m_parts.find(key); found != m_parts.end())
      return found->second;

    const fastgltf::Primitive& primitive = m_asset.meshes[meshIndex].primitives[primitiveIndex];
    std::optional<uint32_t>    part;
    if(primitive.type == fastgltf::PrimitiveType::Triangles) {
      const bool hasMaterial = primitive.materialIndex && *primitive.materialIndex < m_scene.materials.size();
      part                   = uint32_t(m_sources.size());
      m_sources.push_back({.mesh      = meshIndex,
                           .primitive = primitiveIndex,
                           .material  = hasMaterial ? uint32_t(*primitive.materialIndex) : defaultMaterial(),
                           .vertices  = vertexSetOf(meshIndex, primitiveIndex, skin)});
    }
    m_parts[key] = part;
    return part;
  }

  // The vertex set a primitive reads under a skin (or none): an earlier primitive's, if it reads the
  // same accessors under the same skin
  uint32_t vertexSetOf(size_t meshIndex, size_t primitiveIndex, std::optional<size_t> skin) {
    const fastgltf::Primitive& primitive  = m_asset.meshes[meshIndex].primitives[primitiveIndex];
    auto                       accessorOf = [&](std::string_view name) -> std::optional<size_t> {
      const auto found = primitive.findAttribute(name);
      return found == primitive.attributes.end() ? std::nullopt : std::optional(found->accessorIndex);
    };
    Attributes attributes{.skin = skin, .positions = accessorOf("POSITION"), .normals = accessorOf("NORMAL"), .influences = {}};
    for(size_t n = 0; skin; ++n) {
      const auto joints  = accessorOf(attributeOfSet("JOINTS", n));
      const auto weights = accessorOf(attributeOfSet("WEIGHTS", n));
      if(!joints || !weights)
        break;
      attributes.influences.emplace_back(*joints, *weights);
    }

    const auto [found, added] = m_vertexSetIndex.try_emplace(attributes, uint32_t(m_vertexSets.size()));
    if(added)
      m_vertexSets.push_back({.attributes = std::move(attributes), .mesh = meshIndex, .primitive = primitiveIndex});
    return found->second;
  }

  // Each skin a vertex set uses, as its joints stand
  std::string poseSkins() {
    m_poses.resize(m_asset.skins.size());
    for(const VertexSet& set : m_vertexSets) {
      const std::optional<size_t> skinIndex = set.attributes.skin;
      if(!skinIndex || m_poses[*skinIndex])
        continue;
      const fastgltf::Skin&  skin = m_asset.skins[*skinIndex];
      std::vector<glm::mat4> inverseBinds(skin.joints.size(), glm::mat4(1.0f));  // none given: identities
      if(skin.inverseBindMatrices) {
        auto matrices = read<glm::mat4>(*skin.inverseBindMatrices, fastgltf::AccessorType::Mat4);
        if(!matrices || matrices->size() < skin.joints.size())
          return std::format("skin {}: its inverseBindMatrices accessor isn't a MAT4 for each of its {} joints",
                             *skinIndex, skin.joints.size());
        std::copy_n(matrices->begin(), skin.joints.size(), inverseBinds.begin());
      }

      Pose& pose = m_poses[*skinIndex].emplace();
      for(size_t j = 0; j < skin.joints.size(); ++j) {
        if(skin.joints[j] >= m_world.size())
          return std::format("skin {}: its joint {} is node {}, which doesn't exist", *skinIndex, j, skin.joints[j]);
        const glm::mat4 joint = m_world[skin.joints[j]] * inverseBinds[j];
        const glm::mat3 turn(joint);
        pose.joints.push_back(joint);
        pose.normals.push_back(std::abs(glm::determinant(turn)) > kMinJointDeterminant ? glm::transpose(glm::inverse(turn)) :
                                                                                         glm::mat3(0.0f));
      }
    }
    return {};
  }

  // Brings every buffer view the reading needs in from disk in one request, rather than a page fault
  // at a time as the reading meets them
  void prefetchGeometry() const {
    std::vector<std::span<const std::byte>> views;
    auto                                    add = [&](std::optional<size_t> accessor) {
      if(accessor && *accessor < m_asset.accessors.size() && m_asset.accessors[*accessor].bufferViewIndex)
        views.push_back(m_buffers.view(m_asset, *m_asset.accessors[*accessor].bufferViewIndex));
    };
    for(const VertexSet& set : m_vertexSets) {
      add(set.attributes.positions);
      add(set.attributes.normals);
      for(const auto& [joints, weights] : set.attributes.influences) {
        add(joints);
        add(weights);
      }
    }
    for(const Source& source : m_sources)
      add(source.in(m_asset).indicesAccessor);
    core::prefetch(views);
  }

  template <typename Element>
  std::optional<std::vector<Element>> read(size_t index, fastgltf::AccessorType type) const {
    if(index >= m_asset.accessors.size() || m_asset.accessors[index].type != type)
      return std::nullopt;
    const fastgltf::Accessor& accessor = m_asset.accessors[index];
    std::vector<Element>      values(accessor.count);
    fastgltf::copyFromAccessor<Element>(m_asset, accessor, values.data(), [this](const fastgltf::Asset& asset, size_t view) {
      return m_buffers.view(asset, view);
    });
    return values;
  }

  // How many vertices a set has, before it is read: its POSITION accessor's count
  size_t vertexCount(const VertexSet& set) const {
    const std::optional<size_t> positions = set.attributes.positions;
    return positions && *positions < m_asset.accessors.size() ? m_asset.accessors[*positions].count : 0;
  }

  // Reads (and poses) a vertex set into m_scene.vertices[index]; called for every set and part at
  // once, so it touches nothing else. Returns why it couldn't, or empty.
  std::string readVertices(size_t index) const {
    const VertexSet& set  = m_vertexSets[index];
    auto             fail = [&](std::string_view what) {
      return std::format("mesh {} primitive {}: {}", set.mesh, set.primitive, what);
    };

    Vertices& vertices = m_scene.vertices[index];
    if(!set.attributes.positions)
      return fail("no POSITION");
    auto positions = read<glm::vec3>(*set.attributes.positions, fastgltf::AccessorType::Vec3);
    if(!positions)
      return fail("its POSITION accessor isn't VEC3");
    vertices.positions = std::move(*positions);
    if(set.attributes.normals) {
      auto normals = read<glm::vec3>(*set.attributes.normals, fastgltf::AccessorType::Vec3);
      if(!normals || normals->size() != vertices.positions.size())
        return fail("its NORMAL accessor isn't VEC3 for every vertex");
      vertices.normals = std::move(*normals);
    }
    if(set.attributes.skin)
      if(std::string error = pose(set.attributes, *m_poses[*set.attributes.skin], vertices); !error.empty())
        return fail(error);
    return {};
  }

  // Reads a part's triangles into m_scene.parts[index], as readVertices does a set
  std::string readPart(size_t index) const {
    const Source&              source    = m_sources[index];
    const fastgltf::Primitive& primitive = source.in(m_asset);
    auto                       fail      = [&](std::string_view what) {
      return std::format("mesh {} primitive {}: {}", source.mesh, source.primitive, what);
    };

    Part& part         = m_scene.parts[index];
    part.material      = source.material;
    part.vertices      = source.vertices;
    const size_t count = vertexCount(m_vertexSets[source.vertices]);
    if(primitive.indicesAccessor) {
      auto indices = read<uint32_t>(*primitive.indicesAccessor, fastgltf::AccessorType::Scalar);
      if(!indices)
        return fail("its indices accessor isn't SCALAR");
      part.indices = std::move(*indices);
    } else {
      part.indices.resize(count);
      std::iota(part.indices.begin(), part.indices.end(), uint32_t(0));
    }
    part.indices.resize(part.indices.size() - part.indices.size() % 3);  // whole triangles only
    for(const uint32_t i : part.indices)
      if(i >= count)
        return fail(std::format("an index {} past its {} vertices", i, count));
    if(part.indices.empty())
      return fail("no triangles");
    return {};
  }

  // Poses a skinned vertex set, and its normals if it has them, by its skin's joints: each vertex by
  // its joints' matrices, blended by its weights over every set of influences (JOINTS_0 and
  // WEIGHTS_0, then _1, ...). Weights are taken as shares of what they add up to, so weights that
  // don't add up to one still pose. A vertex without weights stays as it is.
  std::string pose(const Attributes& attributes, const Pose& skin, Vertices& vertices) const {
    struct Influences {
      std::vector<glm::u16vec4> joints;
      std::vector<glm::vec4>    weights;
    };
    const size_t            count = vertices.positions.size();
    std::vector<Influences> sets;
    for(size_t n = 0; n < attributes.influences.size(); ++n) {
      // fastgltf::validate has checked their types; normalized integer weights come in as 0..1
      auto j = read<glm::u16vec4>(attributes.influences[n].first, fastgltf::AccessorType::Vec4);
      auto w = read<glm::vec4>(attributes.influences[n].second, fastgltf::AccessorType::Vec4);
      if(!j || !w || j->size() != count || w->size() != count)
        return std::format("its JOINTS_{0} and WEIGHTS_{0} aren't VEC4 for every vertex", n);
      sets.push_back({std::move(*j), std::move(*w)});
    }

    for(size_t v = 0; v < count; ++v) {
      glm::mat4 position(0.0f);
      glm::mat3 normal(0.0f);
      float     sum = 0.0f;
      for(const Influences& set : sets)
        for(glm::length_t k = 0; k < glm::vec4::length(); ++k) {
          const float weight = set.weights[v][k];
          if(!(weight > 0.0f))  // a NaN weight counts for nothing too
            continue;
          const uint16_t joint = set.joints[v][k];
          if(joint >= skin.joints.size())
            return std::format("vertex {} is weighted to joint {} of a skin of {}", v, joint, skin.joints.size());
          position += weight * skin.joints[joint];
          normal += weight * skin.normals[joint];
          sum += weight;
        }
      if(sum < kMinWeightSum)
        continue;
      // the blend of affine matrices has `sum` where a matrix has its 1
      vertices.positions[v] = glm::vec3(position * glm::vec4(vertices.positions[v], 1.0f)) / sum;
      if(!vertices.normals.empty()) {
        const glm::vec3 turned = normal * vertices.normals[v];
        const float     length = glm::length(turned);
        if(length > 0.0f)
          vertices.normals[v] = turned / length;
      }
    }
    return {};
  }

  uint32_t defaultMaterial() {
    if(!m_defaultMaterial) {
      m_defaultMaterial = uint32_t(m_scene.materials.size());
      m_scene.materials.push_back(
          {.name = "default", .baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), .metallic = 0.0f, .roughness = 0.5f});
    }
    return *m_defaultMaterial;
  }

  // A part's mesh, primitive, and skin + 1 (0 for none): a mesh posed by two skins is two parts
  using PartKey = std::tuple<size_t, size_t, size_t>;

  const fastgltf::Asset&                     m_asset;
  const BufferBytes&                         m_buffers;
  Scene&                                     m_scene;
  std::vector<std::optional<size_t>>         m_parents;  // each node's
  std::vector<glm::mat4>                     m_world;    // each node's world transform
  std::vector<std::optional<Pose>>           m_poses;    // each skin's, if a vertex set uses it
  std::vector<VertexSet>                     m_vertexSets;
  std::map<Attributes, uint32_t>             m_vertexSetIndex;
  std::vector<Source>                        m_sources;  // one per part
  std::map<PartKey, std::optional<uint32_t>> m_parts;
  std::optional<uint32_t>                    m_defaultMaterial;
};

}  // namespace

ImportResult importGltf(const std::filesystem::path& path) {
  ImportResult result;
  const auto   fail = [&](std::string_view what) {
    result.scene = {};
    result.error = std::format("{}: {}", path.filename().string(), what);
    return result;
  };

  // Mapped, not read: only what the parts need comes in from disk
  const core::MappedFile file = core::MappedFile::open(path);
  if(!file.ok()) {
    result.error = file.error();
    return result;
  }
  if(file.bytes().empty())
    return fail("the file is empty");

  const std::filesystem::path folder = path.has_parent_path() ? path.parent_path() : std::filesystem::path(".");
  MappedData                  data(file.bytes());
  ChunkClaim                  chunk{.data = &data, .chunk = glbBinaryChunk(file.bytes())};
  fastgltf::Parser            parser(everyExtension());
  parser.setUserPointer(&chunk);
  parser.setBufferAllocationCallback(&ChunkClaim::claim, nullptr);
  // No LoadExternalBuffers: BufferBytes maps external buffers rather than fastgltf reading them whole
  auto loaded = parser.loadGltf(data, folder, fastgltf::Options::None, kParsed);
  if(loaded.error() != fastgltf::Error::None)
    return fail(describe(loaded.error()));
  const fastgltf::Asset& asset = loaded.get();

  for(const auto& extension : asset.extensionsRequired)
    if(std::ranges::find(kUndecodedExtensions, std::string_view(extension)) != kUndecodedExtensions.end())
      return fail(std::format("it needs {}, which the importer can't decode yet", std::string_view(extension)));
  if(const fastgltf::Error invalid = fastgltf::validate(asset); invalid != fastgltf::Error::None)
    return fail(describe(invalid));
  BufferBytes buffers;
  if(std::string error = buffers.resolve(asset, chunk.claimed ? chunk.chunk : std::span<const std::byte>{}, folder);
     !error.empty())
    return fail(error);

  result.scene.name = path.filename().string();
  Importer importer(asset, buffers, result.scene);
  if(std::string error = importer.run(); !error.empty())
    return fail(error);
  if(result.scene.placements.empty())
    return fail("nothing visible in it is made of triangles");
  if(std::string problem = result.scene.firstProblem(); !problem.empty())
    return fail(problem);
  return result;
}

}  // namespace fv::io
