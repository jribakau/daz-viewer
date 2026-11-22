#include "engine/io/gltf_import.hpp"

#include "engine/core/cancel.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/parallel.hpp"
#include "engine/io/ies_profile.hpp"
#include "engine/io/image_decode.hpp"
#include "engine/scene/tangents.hpp"

#include <fastgltf/base64.hpp>
#include <fastgltf/core.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <fastgltf/tools.hpp>

#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_precision.hpp>
#include <simdjson.h>  // fastgltf's: a material's extras, which fastgltf hands over unread

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <format>
#include <map>
#include <set>
#include <numeric>
#include <optional>
#include <string_view>
#include <tuple>

namespace fv::io {

using scene::Material;
using scene::Model;
using scene::Part;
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
// What fastgltf parses: what's drawn, the skins that pose it, and the animations that move its nodes
constexpr fastgltf::Category kParsed = fastgltf::Category::OnlyRenderable | fastgltf::Category::Skins | fastgltf::Category::Animations;

// A GLB is a 12-byte header, then chunks of an 8-byte header (length, type) and their data: the JSON
// chunk first, the binary chunk (if there is one) second.
constexpr uint32_t kGlbMagic            = 0x46546C67;  // "glTF"
constexpr uint32_t kGlbJsonChunkType    = 0x4E4F534A;  // "JSON"
constexpr uint32_t kGlbBinaryChunkType  = 0x004E4942;  // "BIN\0"
constexpr size_t   kGlbHeaderBytes      = 12;
constexpr size_t   kGlbChunkHeaderBytes = 8;
// The id fastgltf's CustomBuffer gets for the GLB binary chunk
constexpr fastgltf::CustomBufferId kGlbChunkId = 1;
// The extension a photometric web's light is (FvIesLight), which fastgltf doesn't read
constexpr std::string_view kExtLightsIes = "EXT_lights_ies";
// What a data URI's base64 payload follows
constexpr std::string_view kBase64Marker = ";base64,";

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

/// A glTF's JSON: a GLB's JSON chunk (its first), or a .gltf's whole text
std::span<const std::byte> gltfJson(std::span<const std::byte> file) {
  if(file.size() < kGlbHeaderBytes + kGlbChunkHeaderBytes || readU32(file, 0) != kGlbMagic)
    return file;
  if(readU32(file, kGlbHeaderBytes + 4) != kGlbJsonChunkType)
    return {};
  const size_t start = kGlbHeaderBytes + kGlbChunkHeaderBytes;
  return file.subspan(start, std::min<size_t>(readU32(file, kGlbHeaderBytes), file.size() - start));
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
/// copies nothing and only the pages the parts and images are read from come in from disk.
/// Anything else (a data URI) gets nullptr, and fastgltf allocates that itself.
struct ChunkClaim {
  const MappedData*          data = nullptr;
  std::span<const std::byte> chunk;
  bool                       claimed = false;

  fastgltf::BufferInfo claim(uint64_t size) {
    if(!claimed && !chunk.empty() && data->here() == chunk.data() && size <= chunk.size()) {
      claimed = true;
      return {.mappedMemory = const_cast<std::byte*>(chunk.data()), .customId = kGlbChunkId};
    }
    return {.mappedMemory = nullptr, .customId = 0};
  }
  static fastgltf::BufferInfo hook(uint64_t size, void* user) { return static_cast<ChunkClaim*>(user)->claim(size); }
};

/// A texture slot of Figure Viewer's own extensions: glTF's textureInfo, with the members
/// Importer::textureOf reads of fastgltf's
struct FvTextureTransform {
  std::array<float, 2>  uvOffset = {0.0f, 0.0f};
  std::array<float, 2>  uvScale  = {1.0f, 1.0f};
  float                 rotation = 0.0f;
  std::optional<size_t> texCoordIndex;
};
struct FvTextureInfo {
  size_t                            textureIndex  = 0;
  size_t                            texCoordIndex = 0;
  std::optional<FvTextureTransform> transform;  ///< KHR_texture_transform's
};

/// FV_materials_specular2's fields (scene::Material::specular2), the old renderer's defaults where
/// one is left out
struct FvSpecular2 {
  float                        factor    = 0.0f;
  float                        roughness = 0.0f;
  std::optional<FvTextureInfo> texture;           ///< the weight in red
  std::optional<FvTextureInfo> roughnessTexture;  ///< the roughness in green
};

/// What a material's JSON says that fastgltf doesn't read: Figure Viewer's own extras and extensions
struct FvMaterial {
  bool film       = false;               ///< extras.fvFilm (scene::Material::film)
  bool woven      = false;               ///< extras.fvWoven (scene::Material::woven)
  bool frontLight = false;               ///< extras.fvEmitsFrontOnly (scene::Material::emitsFrontOnly), an export's
  std::optional<FvSpecular2> specular2;  ///< extensions.FV_materials_specular2
};

/// An EXT_lights_ies profile: its file, in a buffer view or at a URI (beside the glTF, or data:)
struct FvIesProfile {
  std::optional<size_t> bufferView;
  std::string           uri;
  std::string           name;
};

/// A node's EXT_lights_ies light: a point shaped by its profile, its peak `multiplier` candela of
/// `color` (the old renderer's packIesLight)
struct FvIesLight {
  size_t    profile    = 0;
  float     multiplier = 1.0f;
  glm::vec3 color      = glm::vec3(1.0f);
};

/// What a glTF's JSON says that fastgltf doesn't read: Figure Viewer's material extras and extensions,
/// one a material, each KHR_lights_punctual light's size (extras.radius, the old renderer's:
/// metres, a directional light's a sun's in km), 0 where it gives none, and EXT_lights_ies's profiles
/// and lights, one a node
struct FvExtras {
  std::vector<FvMaterial>                materials;
  std::vector<float>                     lightRadii;
  std::vector<FvIesProfile>              iesProfiles;
  std::vector<std::optional<FvIesLight>> iesLights;
};

float numberOr(simdjson::dom::object object, std::string_view key, float fallback) {
  double value = 0.0;
  return object[key].get_double().get(value) == simdjson::SUCCESS ? float(value) : fallback;
}

/// The texture slot `element` holds, if it is one (an object with an index)
std::optional<FvTextureInfo> textureInfoOf(simdjson::simdjson_result<simdjson::dom::element> element) {
  simdjson::dom::object object;
  uint64_t              index = 0;
  if(element.get(object) != simdjson::SUCCESS || object["index"].get_uint64().get(index) != simdjson::SUCCESS)
    return std::nullopt;
  FvTextureInfo info{.textureIndex = size_t(index)};
  uint64_t      texCoord = 0;
  if(object["texCoord"].get_uint64().get(texCoord) == simdjson::SUCCESS)
    info.texCoordIndex = size_t(texCoord);
  simdjson::dom::object moved;
  if(object["extensions"]["KHR_texture_transform"].get(moved) == simdjson::SUCCESS) {
    FvTextureTransform& transform = info.transform.emplace();
    const auto          pair      = [&](std::string_view key, std::array<float, 2>& out) {
      simdjson::dom::array values;
      if(moved[key].get(values) != simdjson::SUCCESS)
        return;
      for(size_t i = 0; i < out.size(); ++i) {
        double value = 0.0;
        if(values.at(i).get_double().get(value) == simdjson::SUCCESS)
          out[i] = float(value);
      }
    };
    pair("offset", transform.uvOffset);
    pair("scale", transform.uvScale);
    transform.rotation = numberOr(moved, "rotation", 0.0f);
    if(moved["texCoord"].get_uint64().get(texCoord) == simdjson::SUCCESS)
      transform.texCoordIndex = size_t(texCoord);
  }
  return info;
}

/// Figure Viewer's extras and extensions in a glTF's JSON (gltfJson), each in the asset's order. A key
/// that's missing or of another type leaves its default; JSON that can't be parsed gives none, and
/// fastgltf has refused it by then.
FvExtras readFvExtras(std::span<const std::byte> json) {
  simdjson::dom::parser  parser;
  simdjson::dom::element root;
  if(parser.parse(reinterpret_cast<const char*>(json.data()), json.size()).get(root) != simdjson::SUCCESS)
    return {};
  FvExtras             out;
  simdjson::dom::array lights;
  if(root["extensions"]["KHR_lights_punctual"]["lights"].get(lights) == simdjson::SUCCESS)
    for(const simdjson::dom::element light : lights) {
      simdjson::dom::object extras;
      out.lightRadii.push_back(
          light["extras"].get(extras) == simdjson::SUCCESS ? std::max(numberOr(extras, "radius", 0.0f), 0.0f) : 0.0f);
    }
  simdjson::dom::array profiles;
  if(root["extensions"][kExtLightsIes]["lights"].get(profiles) == simdjson::SUCCESS)
    for(const simdjson::dom::element profile : profiles) {
      FvIesProfile&    read = out.iesProfiles.emplace_back();
      uint64_t         view = 0;
      std::string_view text;
      if(profile["bufferView"].get_uint64().get(view) == simdjson::SUCCESS)
        read.bufferView = size_t(view);
      if(profile["uri"].get_string().get(text) == simdjson::SUCCESS)
        read.uri = text;
      if(profile["name"].get_string().get(text) == simdjson::SUCCESS)
        read.name = text;
    }
  simdjson::dom::array nodes;
  if(root["nodes"].get(nodes) == simdjson::SUCCESS)
    for(const simdjson::dom::element node : nodes) {
      std::optional<FvIesLight>& light = out.iesLights.emplace_back();
      simdjson::dom::object      ies;
      uint64_t                   profile = 0;
      if(node["extensions"][kExtLightsIes].get(ies) != simdjson::SUCCESS || ies["light"].get_uint64().get(profile) != simdjson::SUCCESS)
        continue;
      light.emplace(FvIesLight{.profile = size_t(profile), .multiplier = numberOr(ies, "multiplier", 1.0f)});
      simdjson::dom::array color;
      if(ies["color"].get(color) == simdjson::SUCCESS && color.size() >= 3)
        for(size_t c = 0; c < 3; ++c) {
          double value = 1.0;
          (void)color.at(c).get_double().get(value);
          light->color[glm::length_t(c)] = float(value);
        }
    }
  simdjson::dom::array materials;
  if(root["materials"].get(materials) != simdjson::SUCCESS)
    return out;
  for(const simdjson::dom::element material : materials) {
    FvMaterial& fv = out.materials.emplace_back();
    (void)material["extras"]["fvFilm"].get_bool().get(fv.film);
    (void)material["extras"]["fvWoven"].get_bool().get(fv.woven);
    (void)material["extras"]["fvEmitsFrontOnly"].get_bool().get(fv.frontLight);
    simdjson::dom::object specular2;
    if(material["extensions"]["FV_materials_specular2"].get(specular2) == simdjson::SUCCESS)
      fv.specular2 = FvSpecular2{.factor           = numberOr(specular2, "specular2Factor", 0.0f),
                                 .roughness        = numberOr(specular2, "specular2RoughnessFactor", 0.0f),
                                 .texture          = textureInfoOf(specular2["specular2Texture"]),
                                 .roughnessTexture = textureInfoOf(specular2["specular2RoughnessTexture"])};
  }
  return out;
}

/// A KHR_lights_punctual light as the scene has it, its size from the radius the file gives it
scene::Light lightOf(const fastgltf::Light& light, float radius) {
  using Type      = scene::Light::Type;
  const Type type = light.type == fastgltf::LightType::Directional ? Type::Directional :
                    light.type == fastgltf::LightType::Spot        ? Type::Spot :
                                                                     Type::Point;
  return {.type      = type,
          .color     = glm::vec3(light.color[0], light.color[1], light.color[2]),
          .intensity = light.intensity,
          .size      = type == Type::Directional ? scene::Light::directionalSize(radius) : radius,
          .innerCone = light.innerConeAngle.value_or(0.0f),
          .outerCone = light.outerConeAngle.value_or(scene::Light::kDefaultOuterCone)};
}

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

/// A material's alphaMode as the scene has it
scene::Material::Alpha alphaOf(fastgltf::AlphaMode mode) {
  switch(mode) {
    case fastgltf::AlphaMode::Mask:
      return scene::Material::Alpha::Mask;
    case fastgltf::AlphaMode::Blend:
      return scene::Material::Alpha::Blend;
    case fastgltf::AlphaMode::Opaque:
      break;
  }
  return scene::Material::Alpha::Opaque;
}

/// The name of a primitive's attribute in set `n` ("JOINTS_0", ...)
std::string attributeOfSet(std::string_view name, size_t n) {
  return std::format("{}_{}", name, n);
}

/// Turns the asset into a model in two passes: walking the nodes decides which primitives become
/// parts, the vertex sets they index and the nodes they are placed at; then the vertex sets (with
/// their skins' influences) and the parts' triangles are read, all of them at once. Nothing is posed:
/// scene::flatten does that.
class Importer {
public:
  Importer(const fastgltf::Asset&       asset,
           const BufferBytes&           buffers,
           const std::filesystem::path& folder,
           const FvExtras&              fv,
           Model&                       model,
           std::vector<std::string>&    notes,
           std::stop_token              stop)
      : m_asset(asset)
      , m_buffers(buffers)
      , m_folder(folder)
      , m_fv(fv)
      , m_model(model)
      , m_notes(notes)
      , m_stop(std::move(stop)) {}

  std::string run() {
    for(size_t m = 0; m < m_asset.materials.size(); ++m) {
      const fastgltf::Material& material = m_asset.materials[m];
      const auto&               pbr      = material.pbrData;
      const auto                name     = std::string(std::string_view(material.name));
      const FvMaterial          fv       = m < m_fv.materials.size() ? m_fv.materials[m] : FvMaterial{};
      const FvSpecular2         second   = fv.specular2.value_or(FvSpecular2{});
      // KHR_materials_specular's, or its defaults where the material has none: glTF's own reflection
      const fastgltf::MaterialSpecular  plain;
      const fastgltf::MaterialSpecular& specular = material.specular ? *material.specular : plain;
      m_model.materials.push_back(
          {.name        = name,
           .alpha       = alphaOf(material.alphaMode),
           .alphaCutoff = material.alphaCutoff,
           .film        = fv.film,
           .woven       = fv.woven,
           .baseColor = glm::vec4(pbr.baseColorFactor[0], pbr.baseColorFactor[1], pbr.baseColorFactor[2], pbr.baseColorFactor[3]),
           .metallic                 = pbr.metallicFactor,
           .roughness                = pbr.roughnessFactor,
           .baseColorTexture         = textureOf(pbr.baseColorTexture, true, name),
           .metallicRoughnessTexture = textureOf(pbr.metallicRoughnessTexture, false, name),
           .normalTexture            = textureOf(material.normalTexture, false, name),
           .normalScale              = material.normalTexture ? material.normalTexture->scale : 1.0f,
           .specular                 = specular.specularFactor,
           .specularColor = glm::vec3(specular.specularColorFactor[0], specular.specularColorFactor[1], specular.specularColorFactor[2]),
           .specularTexture           = textureOf(specular.specularTexture, false, name),
           .specularColorTexture      = textureOf(specular.specularColorTexture, true, name),
           .ior                       = material.ior,
           .specular2                 = second.factor,
           .specular2Roughness        = second.roughness,
           .specular2Texture          = textureOf(second.texture, false, name),
           .specular2RoughnessTexture = textureOf(second.roughnessTexture, false, name),
           // KHR_materials_emissive_strength's strength is in the factor, and kept apart for the
           // Material tab, as the old app showed them
           .emissive = glm::vec3(material.emissiveFactor[0], material.emissiveFactor[1], material.emissiveFactor[2])
                       * float(material.emissiveStrength),
           .emissiveStrength = float(material.emissiveStrength),
           .emissiveTexture  = textureOf(material.emissiveTexture, true, name),
           .emitsFrontOnly   = fv.frontLight});
    }
    if(std::string error = readNodes(); !error.empty())
      return error;
    for(const size_t root : roots())
      visit(root);
    if(std::string error = readSkins(); !error.empty())
      return error;
    readAnimations();

    prefetchGeometry();
    m_model.vertices.resize(m_vertexSets.size());
    m_model.parts.resize(m_sources.size());
    m_model.images.resize(m_imageSources.size());
    // every vertex set, every part's triangles and every image: none of them touches another's. An
    // image that can't be decoded is a note, not an error; each job may leave a note of its own too.
    // A set a normal map or a weave reads gets its tangents from whichever of its reads ends last,
    // while the images decode on.
    const size_t             geometry = m_vertexSets.size() + m_sources.size();
    std::vector<std::string> errors(geometry + m_imageSources.size()), notes(errors.size());
    TangentWaits             waits = tangentWaits();
    core::parallelFor(errors.size(), core::backgroundThreads(), [&](size_t job) {
      core::throwIfStopped(m_stop);
      errors[job] = job < m_vertexSets.size() ? readVertices(job, notes[job]) :
                    job < geometry            ? readPart(job - m_vertexSets.size()) :
                                                readImage(job - geometry, notes[job]);
      if(job < geometry) {
        const size_t set = job < m_vertexSets.size() ? job : m_sources[job - m_vertexSets.size()].vertices;
        if(!waits.mappedParts[set].empty() && waits.reads[set].fetch_sub(1) == 1)
          makeTangents(set, waits.mappedParts[set]);
      }
    });
    releaseDecodeScratch();  // this thread lives on: its helpers' went with them
    for(size_t job = 0; job < geometry; ++job)
      if(!errors[job].empty())
        return std::move(errors[job]);
    for(std::string& note : notes)
      if(!note.empty())
        m_notes.push_back(std::move(note));
    dropUndecodedImages(std::span(errors).subspan(geometry));
    return {};
  }

private:
  // What a vertex set is made of: the accessors it reads and the skin that poses it. Primitives alike
  // in all of these share one set, as a glTF mesh's primitives usually share its vertex arrays.
  struct Attributes {
    std::optional<size_t>                  skin;  // the asset's
    std::optional<size_t>                  positions;
    std::optional<size_t>                  normals;
    std::optional<size_t>                  texCoords;  // TEXCOORD_0
    std::optional<size_t>                  tangents;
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

  // Every node, the hierarchy's rather than the scene walk's (a skin's joints needn't be among the nodes
  // drawn), into the model with each parent before its children. A node with two parents, or in a
  // cycle, is refused.
  std::string readNodes() {
    const size_t                       count = m_asset.nodes.size();
    std::vector<std::optional<size_t>> parents(count);
    for(size_t i = 0; i < count; ++i)
      for(const size_t child : m_asset.nodes[i].children) {
        if(child >= count)
          return std::format("node {} has a child {} that doesn't exist", i, child);
        if(parents[child])
          return std::format("node {} has two parents, {} and {}", child, *parents[child], i);
        parents[child] = i;
      }

    enum class State : uint8_t { Unplaced, InChain, Placed };
    m_nodeIndex.assign(count, 0);
    std::vector<State>  state(count, State::Unplaced);
    std::vector<size_t> depth(count, 0);
    std::vector<size_t> chain;  // a node and those of its ancestors not yet placed, the node first
    for(size_t i = 0; i < count; ++i) {
      chain.clear();
      for(std::optional<size_t> at = i; at && state[*at] != State::Placed; at = parents[*at]) {
        if(state[*at] == State::InChain)
          return std::format("node {} is its own ancestor", *at);
        state[*at] = State::InChain;
        chain.push_back(*at);
      }
      // the chain's eldest first, so each parent is in the model before its child
      for(auto node = chain.rbegin(); node != chain.rend(); ++node) {
        const std::optional<size_t> parent = parents[*node];
        depth[*node]                       = parent ? depth[*parent] + 1 : 0;
        if(depth[*node] > kMaxNodeDepth)
          return std::format("the node hierarchy is deeper than {}", kMaxNodeDepth);
        m_nodeIndex[*node] = uint32_t(m_model.nodes.size());
        m_model.nodes.push_back({.name   = std::string(std::string_view(m_asset.nodes[*node].name)),
                                 .parent = parent ? std::optional(m_nodeIndex[*parent]) : std::nullopt,
                                 .local  = localTransform(m_asset.nodes[*node])});
        state[*node] = State::Placed;
      }
    }
    m_parents = std::move(parents);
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

  // Places the node's primitives and its light at it, and its children's at them. A node
  // KHR_node_visibility hides is skipped with everything below it. A light's range isn't kept: it
  // lights as far as it reaches.
  void visit(size_t nodeIndex) {
    const fastgltf::Node& node = m_asset.nodes[nodeIndex];
    if(!node.visible)
      return;
    if(node.meshIndex) {
      const fastgltf::Mesh& mesh = m_asset.meshes[*node.meshIndex];
      for(size_t p = 0; p < mesh.primitives.size(); ++p)
        if(const auto part = partOf(*node.meshIndex, p, node.skinIndex))
          m_model.placements.push_back({.part = *part, .node = m_nodeIndex[nodeIndex]});
    }
    // EXT_lights_ies stands alone: a node with a KHR light too keeps the IES one (the old renderer's),
    // shaped by its web; one whose web can't be read shines evenly all the same, and one whose web gives
    // no light is dark, as the old renderer drew them
    const std::optional<FvIesLight>& ies = nodeIndex < m_fv.iesLights.size() ? m_fv.iesLights[nodeIndex] : std::nullopt;
    if(ies) {
      const std::shared_ptr<const scene::LightProfile> profile = profileOf(ies->profile);
      if(!m_darkProfiles.contains(ies->profile))
        m_model.lights.push_back(
            {.light = {.type = scene::Light::Type::Point, .color = ies->color, .intensity = ies->multiplier, .profile = profile},
             .node = m_nodeIndex[nodeIndex]});
    } else if(node.lightIndex && *node.lightIndex < m_asset.lights.size()) {
      const size_t l = *node.lightIndex;
      m_model.lights.push_back({.light = lightOf(m_asset.lights[l], l < m_fv.lightRadii.size() ? m_fv.lightRadii[l] : 0.0f),
                                .node = m_nodeIndex[nodeIndex]});
    }
    for(const size_t child : node.children)
      visit(child);
  }

  // EXT_lights_ies's profile `index`, read the first time a light asks for it: from its buffer view, a
  // file beside the glTF or a data URI. None, with a note, where it can't be read (its lights shine
  // evenly), or where it gives no light (in m_darkProfiles: its lights are dark).
  std::shared_ptr<const scene::LightProfile> profileOf(size_t index) {
    if(const auto found = m_profiles.find(index); found != m_profiles.end())
      return found->second;
    std::shared_ptr<const scene::LightProfile>& profile = m_profiles[index];
    if(index >= m_fv.iesProfiles.size()) {
      m_notes.push_back(std::format("an EXT_lights_ies light names profile {}, of {}: it shines evenly", index,
                                    m_fv.iesProfiles.size()));
      return profile;
    }
    const FvIesProfile&        source = m_fv.iesProfiles[index];
    std::vector<std::byte>     decoded;
    core::MappedFile           file;
    std::span<const std::byte> bytes;
    std::string                name = source.name;
    if(source.bufferView && *source.bufferView < m_asset.bufferViews.size())
      bytes = m_buffers.view(m_asset, *source.bufferView);
    else if(source.uri.starts_with("data:")) {
      const size_t marker = source.uri.find(kBase64Marker);
      if(marker != std::string::npos)
        if(auto data = fastgltf::base64::decode(std::string_view(source.uri).substr(marker + kBase64Marker.size())))
          for(const uint8_t byte : data.get())
            decoded.push_back(std::byte(byte));
      bytes = decoded;
    } else if(!source.uri.empty()) {
      const std::filesystem::path path = m_folder / std::filesystem::path(std::u8string(source.uri.begin(), source.uri.end()));
      file  = core::MappedFile::open(path);
      bytes = file.bytes();
      if(name.empty())
        name = source.uri;
      if(!file.ok()) {
        m_notes.push_back(std::format("EXT_lights_ies profile {} (\"{}\") can't be read, so its lights shine evenly: {}",
                                      index, name, file.error()));
        return profile;
      }
    }
    auto parsed = parseIesProfile(bytes, name);
    if(!parsed && parsed.error() == kIesGivesNoLight) {
      m_darkProfiles.insert(index);
      m_notes.push_back(std::format("EXT_lights_ies profile {} (\"{}\") gives no light, so its lights are dark", index, name));
      return profile;
    }
    if(!parsed) {
      m_notes.push_back(std::format("EXT_lights_ies profile {} (\"{}\") can't be read, so its lights shine evenly: {}",
                                    index, name, parsed.error()));
      return profile;
    }
    profile = std::make_shared<const scene::LightProfile>(std::move(*parsed));
    return profile;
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
      const bool hasMaterial = primitive.materialIndex && *primitive.materialIndex < m_model.materials.size();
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
    Attributes attributes{.skin       = skin,
                          .positions  = accessorOf("POSITION"),
                          .normals    = accessorOf("NORMAL"),
                          .texCoords  = accessorOf("TEXCOORD_0"),
                          .tangents   = accessorOf("TANGENT"),
                          .influences = {}};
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

  // Each animation, into the model as a clip of its nodes' translations, rotations and scales, every one
  // in the file's order (a scene file's model.clip is its place among them), one with no channel played
  // too: its morph weights aren't, as morph targets aren't read (a note says so), but they give it its
  // length. A channel whose sampler's keys and values don't agree is left out with a note: what
  // fastgltf::validate would refuse the whole file for (an animation of no channel, two channels on one
  // node's path) the importer takes as it can.
  void readAnimations() {
    size_t weights = 0;
    for(size_t a = 0; a < m_asset.animations.size(); ++a) {
      const fastgltf::Animation& animation = m_asset.animations[a];
      scene::Clip                clip{.name = animation.name.empty() ? std::format("Clip {}", a + 1) :
                                                                       std::string(std::string_view(animation.name))};
      // its first and last keys' times, over every channel read
      bool       timed  = false;
      const auto timeOf = [&](const std::vector<float>& times) {
        clip.start = timed ? std::min(clip.start, times.front()) : times.front();
        clip.end   = timed ? std::max(clip.end, times.back()) : times.back();
        timed      = true;
      };
      for(const fastgltf::AnimationChannel& channel : animation.channels) {
        if(!channel.nodeIndex || *channel.nodeIndex >= m_nodeIndex.size() || channel.samplerIndex >= animation.samplers.size())
          continue;
        const fastgltf::AnimationSampler& sampler = animation.samplers[channel.samplerIndex];
        if(channel.path == fastgltf::AnimationPath::Weights) {
          ++weights;
          ++clip.unplayed;
          if(const auto times = read<float>(sampler.inputAccessor, fastgltf::AccessorType::Scalar);
             times && !times->empty() && std::ranges::is_sorted(*times))
            timeOf(*times);
          continue;
        }
        scene::ClipChannel out{.node = m_nodeIndex[*channel.nodeIndex],
                               .path = channel.path == fastgltf::AnimationPath::Rotation ? scene::ClipPath::Rotation :
                                       channel.path == fastgltf::AnimationPath::Scale    ? scene::ClipPath::Scale :
                                                                                           scene::ClipPath::Translation,
                               .interpolation = sampler.interpolation == fastgltf::AnimationInterpolation::Step ?
                                                    scene::ClipInterpolation::Step :
                                                sampler.interpolation == fastgltf::AnimationInterpolation::CubicSpline ?
                                                    scene::ClipInterpolation::CubicSpline :
                                                    scene::ClipInterpolation::Linear};
        std::optional<std::vector<float>> times = read<float>(sampler.inputAccessor, fastgltf::AccessorType::Scalar);
        if(out.path == scene::ClipPath::Rotation) {
          if(auto values = read<glm::vec4>(sampler.outputAccessor, fastgltf::AccessorType::Vec4))
            out.values = std::move(*values);
        } else if(auto values = read<glm::vec3>(sampler.outputAccessor, fastgltf::AccessorType::Vec3))
          for(const glm::vec3& v : *values)
            out.values.emplace_back(v, 0.0f);
        const size_t perKey = out.interpolation == scene::ClipInterpolation::CubicSpline ? 3 : 1;
        if(!times || times->empty() || out.values.size() != times->size() * perKey || !std::ranges::is_sorted(*times)) {
          m_notes.push_back(std::format("{}: a channel's keys and values don't agree: it is left out", clip.name));
          continue;
        }
        out.times = std::move(*times);
        timeOf(out.times);
        clip.channels.push_back(std::move(out));
      }
      m_model.clips.push_back(std::move(clip));
    }
    if(weights > 0)
      m_notes.push_back(std::format("{} of its animations' channels move morph weights, which aren't played: its morph targets aren't read",
                                    weights));
  }

  // Each skin a vertex set uses, into the model: its joints as the model's nodes, and their inverse
  // bind matrices (identities where the file gives none)
  std::string readSkins() {
    for(const VertexSet& set : m_vertexSets) {
      const std::optional<size_t> skinIndex = set.attributes.skin;
      if(!skinIndex || m_skinIndex.contains(*skinIndex))
        continue;
      const fastgltf::Skin& skin = m_asset.skins[*skinIndex];
      scene::Skin out{.joints = {}, .inverseBinds = std::vector<glm::mat4>(skin.joints.size(), glm::mat4(1.0f))};
      if(skin.inverseBindMatrices) {
        auto matrices = read<glm::mat4>(*skin.inverseBindMatrices, fastgltf::AccessorType::Mat4);
        if(!matrices || matrices->size() < skin.joints.size())
          return std::format("skin {}: its inverseBindMatrices accessor isn't a MAT4 for each of its {} joints",
                             *skinIndex, skin.joints.size());
        std::copy_n(matrices->begin(), skin.joints.size(), out.inverseBinds.begin());
      }
      for(size_t j = 0; j < skin.joints.size(); ++j) {
        if(skin.joints[j] >= m_nodeIndex.size())
          return std::format("skin {}: its joint {} is node {}, which doesn't exist", *skinIndex, j, skin.joints[j]);
        out.joints.push_back(m_nodeIndex[skin.joints[j]]);
      }
      m_skinIndex[*skinIndex] = uint32_t(m_model.skins.size());
      m_model.skins.push_back(std::move(out));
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
      add(set.attributes.texCoords);
      add(set.attributes.tangents);
      for(const auto& [joints, weights] : set.attributes.influences) {
        add(joints);
        add(weights);
      }
    }
    for(const Source& source : m_sources)
      add(source.in(m_asset).indicesAccessor);
    for(const ImageSource& source : m_imageSources)
      if(const auto* view = std::get_if<fastgltf::sources::BufferView>(&m_asset.images[source.image].data))
        views.push_back(m_buffers.view(m_asset, view->bufferViewIndex));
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

  // Reads a vertex set, with its skin's influences, into m_model.vertices[index]; called for every
  // set and part at once, so it touches nothing else but `note`. Returns why it couldn't, or empty.
  std::string readVertices(size_t index, std::string& note) const {
    const VertexSet& set  = m_vertexSets[index];
    auto             fail = [&](std::string_view what) {
      return std::format("mesh {} primitive {}: {}", set.mesh, set.primitive, what);
    };

    scene::ModelVertices& out      = m_model.vertices[index];
    Vertices&             vertices = out.vertices;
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
    if(set.attributes.texCoords) {
      // fastgltf::copyFromAccessor turns normalized integer coordinates into 0..1
      // without them the set still draws, its textures read at one point: a note, not an error
      auto texCoords = read<glm::vec2>(*set.attributes.texCoords, fastgltf::AccessorType::Vec2);
      if(texCoords && texCoords->size() == vertices.positions.size())
        vertices.texCoords = std::move(*texCoords);
      else
        note = fail("its TEXCOORD_0 accessor isn't VEC2 for every vertex, so it's left out: its textures read at one point");
    }
    if(set.attributes.tangents) {
      // without them, made as if the file had none (makeTangents)
      auto tangents = read<glm::vec4>(*set.attributes.tangents, fastgltf::AccessorType::Vec4);
      if(tangents && tangents->size() == vertices.positions.size())
        vertices.tangents = std::move(*tangents);
      else
        note = fail("its TANGENT accessor isn't VEC4 for every vertex, so its tangents are made instead");
    }
    if(!set.attributes.skin)
      return {};
    out.skin = m_skinIndex.at(*set.attributes.skin);
    for(size_t n = 0; n < set.attributes.influences.size(); ++n) {
      // fastgltf::validate has checked their types; normalized integer weights come in as 0..1
      auto joints  = read<glm::u16vec4>(set.attributes.influences[n].first, fastgltf::AccessorType::Vec4);
      auto weights = read<glm::vec4>(set.attributes.influences[n].second, fastgltf::AccessorType::Vec4);
      if(!joints || !weights || joints->size() != vertices.positions.size() || weights->size() != vertices.positions.size())
        return fail(std::format("its JOINTS_{0} and WEIGHTS_{0} aren't VEC4 for every vertex", n));
      out.influences.push_back({.joints = std::move(*joints), .weights = std::move(*weights)});
    }
    return {};
  }

  // Reads a part's triangles into m_model.parts[index], as readVertices does a set
  std::string readPart(size_t index) const {
    const Source&              source    = m_sources[index];
    const fastgltf::Primitive& primitive = source.in(m_asset);
    auto                       fail      = [&](std::string_view what) {
      return std::format("mesh {} primitive {}: {}", source.mesh, source.primitive, what);
    };

    Part& part         = m_model.parts[index];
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

  // A material's texture: one of the model's images (the asset's image read as colour, `srgb`, or as
  // data: each its own), and how its coordinates move; none where the texture has no image to read
  template <typename OptionalInfo>  // fastgltf's optional of a TextureInfo
  scene::TextureRef textureOf(const OptionalInfo& info, bool srgb, std::string_view material) {
    scene::TextureRef ref;
    if(!info || info->textureIndex >= m_asset.textures.size())
      return ref;
    const fastgltf::Texture& texture = m_asset.textures[info->textureIndex];
    // KHR_texture_basisu's KTX2 first, its plain `source` (PNG or JPEG) in case that can't be read
    std::optional<size_t> image, fallback;
    if(texture.basisuImageIndex && *texture.basisuImageIndex < m_asset.images.size())
      image = *texture.basisuImageIndex;
    if(texture.imageIndex && *texture.imageIndex < m_asset.images.size())
      (image ? fallback : image) = *texture.imageIndex;
    if(!image) {
      m_notes.push_back(std::format("material \"{}\": a texture with no image it can read, left out", material));
      return ref;
    }
    const auto [found, added] = m_imageIndex.try_emplace({*image, srgb}, uint32_t(m_imageSources.size()));
    if(added)
      m_imageSources.push_back({.image = *image, .fallback = fallback, .srgb = srgb});
    ref.image        = found->second;
    size_t texCoords = info->texCoordIndex;
    if(info->transform) {
      ref.offset   = glm::vec2(info->transform->uvOffset[0], info->transform->uvOffset[1]);
      ref.scale    = glm::vec2(info->transform->uvScale[0], info->transform->uvScale[1]);
      ref.rotation = info->transform->rotation;
      if(info->transform->texCoordIndex)
        texCoords = *info->transform->texCoordIndex;
    }
    if(texCoords != 0)
      m_notes.push_back(std::format("material \"{}\": a texture on TEXCOORD_{}, read through TEXCOORD_0", material, texCoords));
    return ref;
  }

  // Decodes an image the materials read into m_model.images[index], as readVertices does a set: its
  // asset image, or its fallback where that can't be (which `note` says). Returns why neither could
  // be, or empty.
  std::string readImage(size_t index, std::string& note) {
    const ImageSource& source = m_imageSources[index];
    const std::string  error  = decode(source.image, source.srgb, m_model.images[index]);
    if(error.empty())
      return {};
    if(source.fallback && decode(*source.fallback, source.srgb, m_model.images[index]).empty()) {
      note = std::format("{} read in place of {}, which couldn't be: {}", described(*source.fallback),
                         described(source.image), error);
      return {};
    }
    return std::format("{} left out: {}", described(source.image), error);
  }

  // The asset's image `image` decoded into `out`, as colour when `srgb`; why it couldn't be, or empty
  std::string decode(size_t image, bool srgb, std::shared_ptr<const scene::Image>& out) const {
    core::MappedFile                 file;  // an image in a file of its own, mapped while it is decoded
    std::string                      error;
    const std::span<const std::byte> bytes = std::visit(
        fastgltf::visitor{
            [&](const fastgltf::sources::BufferView& view) { return m_buffers.view(m_asset, view.bufferViewIndex); },
            [](const fastgltf::sources::Array& array) {
              return std::span<const std::byte>(array.bytes.data(), array.bytes.size());
            },
            [](const fastgltf::sources::Vector& vector) { return std::span<const std::byte>(vector.bytes); },
            [](const fastgltf::sources::ByteView& view) { return view.bytes; },
            [&](const fastgltf::sources::URI& uri) {
              if(!uri.uri->isLocalPath()) {
                error = "its URI isn't a file beside the glTF";
                return std::span<const std::byte>{};
              }
              file = core::MappedFile::open(m_folder / uri.uri->fspath());
              if(!file.ok())
                error = file.error();
              return file.bytes();
            },
            [&](const auto&) {
              error = "its data is somewhere the importer can't read";
              return std::span<const std::byte>{};
            },
        },
        m_asset.images[image].data);
    if(!error.empty())
      return error;
    DecodedImage decoded = decodeImage(bytes, srgb);
    if(!decoded.ok())
      return std::move(decoded.error);
    // what the Material tab calls it: its name, else its file's, else its place
    decoded.image.source = std::string(std::string_view(m_asset.images[image].name));
    if(const auto* uri = std::get_if<fastgltf::sources::URI>(&m_asset.images[image].data); decoded.image.source.empty() && uri)
      decoded.image.source = uri->uri->fspath().filename().string();
    if(decoded.image.source.empty())
      decoded.image.source = std::format("image {}", image);
    out = std::make_shared<const scene::Image>(std::move(decoded.image));
    return {};
  }

  // An asset image, for a note: its index and name
  std::string described(size_t image) const {
    return std::format("image {} (\"{}\")", image, std::string_view(m_asset.images[image].name));
  }

  // Each vertex set's parts that read its tangents (readsTangents), and the reads its tangents wait
  // for: its own and theirs (none for a set nothing reads them of)
  struct TangentWaits {
    std::vector<std::vector<uint32_t>> mappedParts;
    std::vector<std::atomic<size_t>>   reads;
  };
  // Whether a material reads its vertices' tangents: its normal map bends about them, and a weave's
  // warp runs along them
  static bool readsTangents(const Material& material) {
    return material.normalTexture.image || (material.woven && material.alpha == Material::Alpha::Blend);
  }
  TangentWaits tangentWaits() const {
    TangentWaits waits{.mappedParts = std::vector<std::vector<uint32_t>>(m_vertexSets.size()),
                       .reads       = std::vector<std::atomic<size_t>>(m_vertexSets.size())};
    for(size_t p = 0; p < m_sources.size(); ++p)
      if(readsTangents(m_model.materials[m_sources[p].material]))
        waits.mappedParts[m_sources[p].vertices].push_back(uint32_t(p));
    for(size_t set = 0; set < m_vertexSets.size(); ++set)
      waits.reads[set] = waits.mappedParts[set].size() + 1;
    return waits;
  }

  // Tangents for vertex set `set`, which the file gave none, over the triangles of `mappedParts`
  // (scene::tangentsOf). Called once its vertices and those parts are read, so it touches nothing
  // the other jobs do; after a failed read it makes whatever the reads left, which the import drops.
  void makeTangents(size_t set, std::span<const uint32_t> mappedParts) {
    Vertices& vertices = m_model.vertices[set].vertices;
    if(!vertices.tangents.empty())
      return;
    std::vector<std::span<const uint32_t>> lists;
    for(const uint32_t p : mappedParts)
      lists.push_back(m_model.parts[p].indices.items());
    vertices.tangents = scene::tangentsOf(vertices, lists);
  }

  // Takes the images that couldn't be decoded (`errors` says why, one an image) out of the model, and
  // the textures that read them out of its materials, noting each
  void dropUndecodedImages(std::span<std::string> errors) {
    std::vector<std::optional<uint32_t>>             kept(errors.size());
    std::vector<std::shared_ptr<const scene::Image>> images;
    for(size_t i = 0; i < errors.size(); ++i) {
      if(!errors[i].empty()) {
        m_notes.push_back(std::move(errors[i]));
        continue;
      }
      kept[i] = uint32_t(images.size());
      images.push_back(std::move(m_model.images[i]));
    }
    m_model.images = std::move(images);
    for(Material& material : m_model.materials)
      for(scene::TextureRef* texture : material.textures())
        if(texture->image)
          texture->image = kept[*texture->image];
  }

  uint32_t defaultMaterial() {
    if(!m_defaultMaterial) {
      m_defaultMaterial = uint32_t(m_model.materials.size());
      m_model.materials.push_back(
          {.name = "default", .baseColor = glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), .metallic = 0.0f, .roughness = 0.5f});
    }
    return *m_defaultMaterial;
  }

  // A part's mesh, primitive, and skin + 1 (0 for none): a mesh posed by two skins is two parts
  using PartKey = std::tuple<size_t, size_t, size_t>;
  // An image of the model's: the asset's image, the one read in its place if it can't be, and whether
  // it is read as colour
  struct ImageSource {
    size_t                image = 0;
    std::optional<size_t> fallback;
    bool                  srgb = false;
  };

  const fastgltf::Asset&                      m_asset;
  const BufferBytes&                          m_buffers;
  const std::filesystem::path&                m_folder;  // what an image's URI is relative to
  const FvExtras&                             m_fv;      // readFvExtras
  Model&                                      m_model;
  std::vector<std::string>&                   m_notes;
  std::stop_token                             m_stop;  // run() stops where it next looks, throwing core::Cancelled
  std::vector<ImageSource>                    m_imageSources;  // one a model image
  std::map<std::pair<size_t, bool>, uint32_t> m_imageIndex;    // each asset image and use: its model image
  std::vector<std::optional<size_t>>          m_parents;       // each asset node's
  std::vector<uint32_t>                       m_nodeIndex;     // each asset node's index in the model
  std::map<size_t, uint32_t>                  m_skinIndex;     // each skin used: the asset's index, the model's
  std::vector<VertexSet>                      m_vertexSets;
  std::map<Attributes, uint32_t>              m_vertexSetIndex;
  std::vector<Source>                         m_sources;  // one per part
  std::map<PartKey, std::optional<uint32_t>>  m_parts;
  std::optional<uint32_t>                     m_defaultMaterial;
  std::map<size_t, std::shared_ptr<const scene::LightProfile>> m_profiles;  // EXT_lights_ies's, read once each
  std::set<size_t> m_darkProfiles;  // of those, the ones that give no light: their lights are dark
};

}  // namespace

ImportResult importGltf(const std::filesystem::path& path, std::stop_token stop) {
  ImportResult result;
  const auto   fail = [&](std::string_view what) {
    result.model = {};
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
  parser.setBufferAllocationCallback(&ChunkClaim::hook, nullptr);
  // No LoadExternalBuffers: BufferBytes maps external buffers rather than fastgltf reading them whole
  auto loaded = parser.loadGltf(data, folder, fastgltf::Options::None, kParsed);
  if(loaded.error() != fastgltf::Error::None)
    return fail(describe(loaded.error()));
  fastgltf::Asset& asset = loaded.get();

  for(const auto& extension : asset.extensionsRequired)
    if(std::ranges::find(kUndecodedExtensions, std::string_view(extension)) != kUndecodedExtensions.end())
      return fail(std::format("it needs {}, which the importer can't decode yet", std::string_view(extension)));
  // validated without its animations: a fault of one is the importer's to leave out (readAnimations), not
  // a reason to refuse a model that drew before animations were read
  std::vector<fastgltf::Animation> animations = std::exchange(asset.animations, {});
  const fastgltf::Error            invalid    = fastgltf::validate(asset);
  asset.animations                            = std::move(animations);
  if(invalid != fastgltf::Error::None)
    return fail(describe(invalid));
  BufferBytes buffers;
  if(std::string error = buffers.resolve(asset, chunk.claimed ? chunk.chunk : std::span<const std::byte>{}, folder);
     !error.empty())
    return fail(error);

  result.model.name = path.filename().string();
  // what fastgltf leaves unread: Figure Viewer's own material extras and extensions, and lights' sizes
  const FvExtras fv = readFvExtras(gltfJson(file.bytes()));
  Importer       importer(asset, buffers, folder, fv, result.model, result.notes, std::move(stop));
  if(std::string error = importer.run(); !error.empty())
    return fail(error);
  // lights alone light nothing the renderer draws (SceneBuilder builds a scene of triangles)
  if(result.model.placements.empty())
    return fail("nothing visible in it is made of triangles");
  if(std::string problem = result.model.firstProblem(); !problem.empty())
    return fail(problem);
  return result;
}

}  // namespace fv::io
