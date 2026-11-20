#include "engine/io/gltf_import.hpp"

#include "engine/core/mapped_file.hpp"

#include <fastgltf/core.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <fastgltf/tools.hpp>

#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <execution>
#include <format>
#include <map>
#include <numeric>
#include <optional>
#include <string_view>

namespace fv::io {

using scene::Material;
using scene::Part;
using scene::Scene;

namespace {

// Compressed geometry needs a decoder the importer doesn't have yet
constexpr std::array<std::string_view, 3> kUndecodedExtensions = {
    "KHR_draco_mesh_compression",
    "EXT_meshopt_compression",
    "KHR_meshopt_compression",
};
// How deep a node hierarchy may go before it is taken for a cycle
constexpr int kMaxNodeDepth = 256;

// A GLB is a 12-byte header, then chunks of an 8-byte header (length, type) and their data: the JSON
// chunk first, the binary chunk (if there is one) second.
constexpr uint32_t kGlbMagic            = 0x46546C67;  // "glTF"
constexpr uint32_t kGlbBinaryChunkType  = 0x004E4942;  // "BIN\0"
constexpr size_t   kGlbHeaderBytes      = 12;
constexpr size_t   kGlbChunkHeaderBytes = 8;
// The id fastgltf's CustomBuffer gets for the GLB binary chunk
constexpr fastgltf::CustomBufferId kGlbChunkId = 1;

fastgltf::Extensions everyExtension()
{
  fastgltf::Extensions all = fastgltf::Extensions::None;
  for(const auto& [name, extension] : fastgltf::extensionStrings)
    all |= extension;
  return all;
}

std::string describe(fastgltf::Error error)
{
  return std::format("{} ({})", fastgltf::getErrorMessage(error), fastgltf::getErrorName(error));
}

uint32_t readU32(std::span<const std::byte> bytes, size_t offset)
{
  uint32_t value = 0;
  std::memcpy(&value, bytes.data() + offset, sizeof(value));
  return value;
}

/// Where a GLB's binary chunk data lies in the file: empty for a .gltf, or a GLB without one
std::span<const std::byte> glbBinaryChunk(std::span<const std::byte> file)
{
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
class MappedData final : public fastgltf::GltfDataGetter
{
public:
  explicit MappedData(std::span<const std::byte> bytes)
      : m_bytes(bytes)
  {
  }

  void read(void* destination, std::size_t count) override
  {
    count = std::min(count, m_bytes.size() - m_offset);
    if(count > 0 && destination != here())
      std::memcpy(destination, here(), count);
    m_offset += count;
  }

  std::span<std::byte> read(std::size_t count, std::size_t padding) override
  {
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
struct ChunkClaim
{
  const MappedData*          data = nullptr;
  std::span<const std::byte> chunk;
  bool                       claimed = false;

  static fastgltf::BufferInfo claim(uint64_t size, void* user)
  {
    auto& self = *static_cast<ChunkClaim*>(user);
    if(!self.claimed && !self.chunk.empty() && self.data->here() == self.chunk.data() && size <= self.chunk.size())
    {
      self.claimed = true;
      return {.mappedMemory = const_cast<std::byte*>(self.chunk.data()), .customId = kGlbChunkId};
    }
    return {.mappedMemory = nullptr, .customId = 0};
  }
};

/// Every buffer's bytes, wherever they are: the GLB chunk and external files mapped, data URIs as
/// fastgltf decoded them.
class BufferBytes
{
public:
  std::string resolve(const fastgltf::Asset& asset, std::span<const std::byte> glbChunk, const std::filesystem::path& folder)
  {
    using Bytes = std::span<const std::byte>;
    for(size_t i = 0; i < asset.buffers.size(); ++i)
    {
      const fastgltf::Buffer& buffer = asset.buffers[i];
      std::string             error;
      const Bytes             bytes = std::visit(
          fastgltf::visitor{
              [&](const fastgltf::sources::CustomBuffer& custom) -> Bytes {
                if(custom.id != kGlbChunkId)
                  error = "an unknown custom buffer";
                return custom.id == kGlbChunkId ? glbChunk : Bytes{};
              },
              [](const fastgltf::sources::Array& array) -> Bytes { return {array.bytes.data(), array.bytes.size_bytes()}; },
              [](const fastgltf::sources::Vector& vector) -> Bytes { return {vector.bytes.data(), vector.bytes.size()}; },
              [](const fastgltf::sources::ByteView& view) -> Bytes { return view.bytes; },
              [&](const fastgltf::sources::URI& uri) -> Bytes {
                if(!uri.uri->isLocalPath())
                {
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
  std::span<const std::byte> view(const fastgltf::Asset& asset, size_t index) const
  {
    const fastgltf::BufferView& view = asset.bufferViews[index];
    return m_buffers[view.bufferIndex].subspan(view.byteOffset, view.byteLength);
  }

private:
  std::vector<std::span<const std::byte>> m_buffers;
  std::vector<core::MappedFile>           m_files;  // moving one keeps its mapping where it is
};

glm::mat4 localTransform(const fastgltf::Node& node)
{
  if(const auto* m = std::get_if<fastgltf::math::fmat4x4>(&node.transform))
  {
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

std::vector<size_t> rootNodes(const fastgltf::Asset& asset)
{
  if(!asset.scenes.empty())
  {
    const size_t scene = std::min(asset.defaultScene.value_or(0), asset.scenes.size() - 1);
    return {asset.scenes[scene].nodeIndices.begin(), asset.scenes[scene].nodeIndices.end()};
  }
  std::vector<bool> isChild(asset.nodes.size(), false);
  for(const fastgltf::Node& node : asset.nodes)
    for(const size_t child : node.children)
      if(child < isChild.size())
        isChild[child] = true;
  std::vector<size_t> roots;
  for(size_t i = 0; i < asset.nodes.size(); ++i)
    if(!isChild[i])
      roots.push_back(i);
  return roots;
}

/// Turns the asset into the scene in two passes: walking the nodes decides which primitives become
/// parts and where they are placed, then the parts' geometry is read, all of them at once.
class Importer
{
public:
  Importer(const fastgltf::Asset& asset, const BufferBytes& buffers, Scene& scene)
      : m_asset(asset)
      , m_buffers(buffers)
      , m_scene(scene)
  {
  }

  std::string run()
  {
    for(const fastgltf::Material& material : m_asset.materials)
    {
      const auto& pbr = material.pbrData;
      m_scene.materials.push_back({.name      = std::string(std::string_view(material.name)),
                                   .baseColor = glm::vec4(pbr.baseColorFactor[0], pbr.baseColorFactor[1],
                                                          pbr.baseColorFactor[2], pbr.baseColorFactor[3]),
                                   .metallic  = pbr.metallicFactor,
                                   .roughness = pbr.roughnessFactor});
    }
    for(const size_t root : rootNodes(m_asset))
      if(std::string error = visit(root, glm::mat4(1.0f), 0); !error.empty())
        return error;

    prefetchGeometry();
    m_scene.parts.resize(m_sources.size());
    std::vector<std::string> errors(m_sources.size());
    std::vector<size_t>      parts(m_sources.size());
    std::iota(parts.begin(), parts.end(), size_t(0));
    std::for_each(std::execution::par, parts.begin(), parts.end(), [&](size_t part) { errors[part] = readPart(part); });
    for(std::string& error : errors)
      if(!error.empty())
        return std::move(error);
    return {};
  }

private:
  // Where a part comes from
  struct Source
  {
    size_t   mesh      = 0;
    size_t   primitive = 0;
    uint32_t material  = 0;

    const fastgltf::Primitive& in(const fastgltf::Asset& asset) const { return asset.meshes[mesh].primitives[primitive]; }
  };

  std::string visit(size_t nodeIndex, const glm::mat4& parent, int depth)
  {
    if(nodeIndex >= m_asset.nodes.size())
      return std::format("node {} doesn't exist", nodeIndex);
    if(depth > kMaxNodeDepth)
      return std::format("the node hierarchy is deeper than {} (a cycle?)", kMaxNodeDepth);
    const fastgltf::Node& node    = m_asset.nodes[nodeIndex];
    const glm::mat4       toWorld = parent * localTransform(node);

    if(node.meshIndex && *node.meshIndex < m_asset.meshes.size())
    {
      const fastgltf::Mesh& mesh = m_asset.meshes[*node.meshIndex];
      for(size_t p = 0; p < mesh.primitives.size(); ++p)
        if(const auto part = partOf(*node.meshIndex, p))
          m_scene.placements.push_back({.part = *part, .toWorld = toWorld});
    }
    for(const size_t child : node.children)
      if(std::string error = visit(child, toWorld, depth + 1); !error.empty())
        return error;
    return {};
  }

  // The part a mesh's primitive becomes, decided the first time it is met; nullopt for a primitive
  // that isn't triangles (skipped)
  std::optional<uint32_t> partOf(size_t meshIndex, size_t primitiveIndex)
  {
    const auto key = std::pair{meshIndex, primitiveIndex};
    if(auto found = m_parts.find(key); found != m_parts.end())
      return found->second;

    const fastgltf::Primitive& primitive = m_asset.meshes[meshIndex].primitives[primitiveIndex];
    std::optional<uint32_t>    part;
    if(primitive.type == fastgltf::PrimitiveType::Triangles)
    {
      const bool hasMaterial = primitive.materialIndex && *primitive.materialIndex < m_scene.materials.size();
      part                   = uint32_t(m_sources.size());
      m_sources.push_back({.mesh      = meshIndex,
                           .primitive = primitiveIndex,
                           .material  = hasMaterial ? uint32_t(*primitive.materialIndex) : defaultMaterial()});
    }
    m_parts[key] = part;
    return part;
  }

  // Brings every buffer view the parts read in from disk in one request, rather than a page fault at a
  // time as the reading meets them
  void prefetchGeometry() const
  {
    std::vector<std::span<const std::byte>> views;
    auto add = [&](size_t accessor) {
      if(accessor < m_asset.accessors.size() && m_asset.accessors[accessor].bufferViewIndex)
        views.push_back(m_buffers.view(m_asset, *m_asset.accessors[accessor].bufferViewIndex));
    };
    for(const Source& source : m_sources)
    {
      const fastgltf::Primitive& primitive = source.in(m_asset);
      for(const char* attribute : {"POSITION", "NORMAL"})
        if(const auto found = primitive.findAttribute(attribute); found != primitive.attributes.end())
          add(found->accessorIndex);
      if(primitive.indicesAccessor)
        add(*primitive.indicesAccessor);
    }
    core::prefetch(views);
  }

  template <typename Element>
  std::optional<std::vector<Element>> read(size_t index, fastgltf::AccessorType type) const
  {
    if(index >= m_asset.accessors.size() || m_asset.accessors[index].type != type)
      return std::nullopt;
    const fastgltf::Accessor& accessor = m_asset.accessors[index];
    std::vector<Element>      values(accessor.count);
    fastgltf::copyFromAccessor<Element>(m_asset, accessor, values.data(),
                                        [this](const fastgltf::Asset& asset, size_t view) { return m_buffers.view(asset, view); });
    return values;
  }

  // Reads a part's geometry into m_scene.parts[index]; called for every part at once, so it touches
  // nothing else. Returns why it couldn't, or empty.
  std::string readPart(size_t index) const
  {
    const Source&              source    = m_sources[index];
    const fastgltf::Primitive& primitive = source.in(m_asset);
    auto fail = [&](std::string_view what) { return std::format("mesh {} primitive {}: {}", source.mesh, source.primitive, what); };

    Part& part     = m_scene.parts[index];
    part.material  = source.material;
    const auto position = primitive.findAttribute("POSITION");
    if(position == primitive.attributes.end())
      return fail("no POSITION");
    auto positions = read<glm::vec3>(position->accessorIndex, fastgltf::AccessorType::Vec3);
    if(!positions)
      return fail("its POSITION accessor isn't VEC3");
    part.positions = std::move(*positions);

    if(primitive.indicesAccessor)
    {
      auto indices = read<uint32_t>(*primitive.indicesAccessor, fastgltf::AccessorType::Scalar);
      if(!indices)
        return fail("its indices accessor isn't SCALAR");
      part.indices = std::move(*indices);
    }
    else
    {
      part.indices.resize(part.positions.size());
      std::iota(part.indices.begin(), part.indices.end(), uint32_t(0));
    }
    part.indices.resize(part.indices.size() - part.indices.size() % 3);  // whole triangles only
    for(const uint32_t i : part.indices)
      if(i >= part.positions.size())
        return fail(std::format("an index {} past its {} vertices", i, part.positions.size()));
    if(part.indices.empty())
      return fail("no triangles");

    const auto normal = primitive.findAttribute("NORMAL");
    if(normal != primitive.attributes.end())
    {
      auto normals = read<glm::vec3>(normal->accessorIndex, fastgltf::AccessorType::Vec3);
      if(!normals || normals->size() != part.positions.size())
        return fail("its NORMAL accessor isn't VEC3 for every vertex");
      part.normals = std::move(*normals);
    }
    else
    {
      part.normals = faceNormals(part.positions, part.indices);
    }
    return {};
  }

  uint32_t defaultMaterial()
  {
    if(!m_defaultMaterial)
    {
      m_defaultMaterial = uint32_t(m_scene.materials.size());
      m_scene.materials.push_back({.name = "default", .baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), .metallic = 0.0f, .roughness = 0.5f});
    }
    return *m_defaultMaterial;
  }

  const fastgltf::Asset&                                        m_asset;
  const BufferBytes&                                            m_buffers;
  Scene&                                                        m_scene;
  std::vector<Source>                                           m_sources;  // one per part
  std::map<std::pair<size_t, size_t>, std::optional<uint32_t>> m_parts;
  std::optional<uint32_t>                                       m_defaultMaterial;
};

}  // namespace

std::vector<glm::vec3> faceNormals(const std::vector<glm::vec3>& positions, const std::vector<uint32_t>& indices)
{
  std::vector<glm::vec3> normals(positions.size(), glm::vec3(0.0f));
  for(size_t i = 0; i + 2 < indices.size(); i += 3)
  {
    const uint32_t a = indices[i], b = indices[i + 1], c = indices[i + 2];
    if(a >= positions.size() || b >= positions.size() || c >= positions.size())
      continue;
    // the cross product's length is twice the triangle's area: larger faces weigh more
    const glm::vec3 n = glm::cross(positions[b] - positions[a], positions[c] - positions[a]);
    normals[a] += n;
    normals[b] += n;
    normals[c] += n;
  }
  for(glm::vec3& n : normals)
  {
    const float length = glm::length(n);
    n                  = length > 0.0f ? n / length : glm::vec3(0.0f, 0.0f, 1.0f);
  }
  return normals;
}

ImportResult importGltf(const std::filesystem::path& path)
{
  ImportResult result;
  const auto   fail = [&](std::string_view what) {
    result.scene = {};
    result.error = std::format("{}: {}", path.filename().string(), what);
    return result;
  };

  // Mapped, not read: only what the parts need comes in from disk
  const core::MappedFile file = core::MappedFile::open(path);
  if(!file.ok())
  {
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
  auto loaded = parser.loadGltf(data, folder, fastgltf::Options::None, fastgltf::Category::OnlyRenderable);
  if(loaded.error() != fastgltf::Error::None)
    return fail(describe(loaded.error()));
  const fastgltf::Asset& asset = loaded.get();

  for(const auto& extension : asset.extensionsRequired)
    if(std::ranges::find(kUndecodedExtensions, std::string_view(extension)) != kUndecodedExtensions.end())
      return fail(std::format("it needs {}, which the importer can't decode yet", std::string_view(extension)));
  if(const fastgltf::Error invalid = fastgltf::validate(asset); invalid != fastgltf::Error::None)
    return fail(describe(invalid));
  BufferBytes buffers;
  if(std::string error = buffers.resolve(asset, chunk.claimed ? chunk.chunk : std::span<const std::byte>{}, folder); !error.empty())
    return fail(error);

  result.scene.name = path.filename().string();
  Importer importer(asset, buffers, result.scene);
  if(std::string error = importer.run(); !error.empty())
    return fail(error);
  if(result.scene.placements.empty())
    return fail("nothing in it is made of triangles");
  if(std::string problem = result.scene.firstProblem(); !problem.empty())
    return fail(problem);
  return result;
}

}  // namespace fv::io
