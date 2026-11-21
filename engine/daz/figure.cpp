#include "engine/daz/figure.hpp"

#include "engine/core/mapped_file.hpp"
#include "engine/daz/layered.hpp"
#include "engine/daz/material.hpp"
#include "engine/daz/mesh.hpp"
#include "engine/daz/preset.hpp"
#include "engine/io/image_decode.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <cctype>
#include <future>
#include <map>
#include <optional>
#include <span>

namespace fv::daz {

namespace {
// DSON's lengths are centimetres; the scene's are metres
constexpr float kMetresPerCentimetre = 0.01f;
// a polygon's row in a polylist: its polygon group, its material group, then its corners
constexpr size_t kPolygonHead = 2;
constexpr size_t kTriangle    = 3;
// an RGBA8 texel: its bytes, and where its alpha is
constexpr size_t kRgba  = 4;
constexpr size_t kAlpha = 3;
constexpr auto   kWhite = std::byte{0xFF};

// A DSON array of strings
std::vector<std::string> stringsOf(std::optional<Element> array) {
  std::vector<std::string> out;
  simdjson::dom::array     items;
  if(array && array->get_array().get(items) == simdjson::SUCCESS)
    for(const Element item : items) {
      std::string_view text;
      if(item.get_string().get(text) == simdjson::SUCCESS)
        out.emplace_back(text);
    }
  return out;
}

// A table a member of `e` holds in its "values" ("vertices": {"count": n, "values": [...]})
std::optional<Element> valuesOf(Element e, std::string_view key) {
  const auto holder = member(e, key);
  return holder ? member(*holder, "values") : std::nullopt;
}

// A geometry's polygons, and the names of its material groups
struct Geometry {
  PolygonMesh              mesh;
  std::vector<std::string> groups;
};

std::expected<Geometry, std::string> readGeometry(Element entry, std::string_view name) {
  Geometry             out;
  const auto           vertices = valuesOf(entry, "vertices");
  const auto           polygons = valuesOf(entry, "polylist");
  simdjson::dom::array rows;
  const bool noPolygons = !polygons || polygons->get_array().get(rows) != simdjson::SUCCESS || rows.size() == 0;
  if(vertices && noPolygons && valuesOf(entry, "polyline_list"))
    return std::unexpected(std::format("geometry {} is strands (strand-based hair), which aren't drawn yet", name));
  if(!vertices || !polygons)
    return std::unexpected(std::format("geometry {} has no vertices or polygons", name));
  bool fits = eachRow(*vertices, [&](std::span<const double> row) {
    out.mesh.positions.push_back(row.size() >= 3 ? glm::vec3(float(row[0]), float(row[1]), float(row[2])) : glm::vec3(0.0f));
  });
  out.mesh.polygonStart.push_back(0);
  fits = fits && eachRow(*polygons, [&](std::span<const double> row) {
           if(row.size() < kPolygonHead + kTriangle)
             return;
           out.mesh.materialOf.push_back(uint32_t(row[1]));
           for(size_t c = kPolygonHead; c < row.size(); ++c)
             out.mesh.corners.push_back(uint32_t(row[c]));
           out.mesh.polygonStart.push_back(uint32_t(out.mesh.corners.size()));
         });
  if(!fits)
    return std::unexpected(std::format("geometry {}'s vertices or polygons aren't tables of numbers", name));
  for(const uint32_t corner : out.mesh.corners)
    if(corner >= out.mesh.positions.size())
      return std::unexpected(
          std::format("geometry {} has a polygon on vertex {} of {}", name, corner, out.mesh.positions.size()));
  out.groups = stringsOf(valuesOf(entry, "polygon_material_groups"));
  return out;
}

UvSet readUvSet(Element entry) {
  UvSet out;
  if(const auto uvs = valuesOf(entry, "uvs"))
    eachRow(*uvs, [&](std::span<const double> row) {
      // DSON's v runs up the image, as OpenGL's: the renderer's runs down it
      out.uvs.push_back(row.size() >= 2 ? glm::vec2(float(row[0]), 1.0f - float(row[1])) : glm::vec2(0.0f));
    });
  if(const auto corners = member(entry, "polygon_vertex_indices"))
    eachRow(*corners, [&](std::span<const double> row) {
      if(row.size() >= 3)
        out.atCorner[uint64_t(row[0]) << 32 | uint64_t(row[1])] = uint32_t(row[2]);
    });
  return out;
}

// An image's levels from `maxSize` down, its larger ones dropped (each level is half the one above,
// at least a texel: image_decode.cpp's)
void keepUpTo(scene::Image& image, uint32_t maxSize) {
  size_t drop = 0;
  while(drop + 1 < image.levels.size() && std::max(image.width, image.height) > maxSize) {
    image.width  = std::max(image.width / 2, 1u);
    image.height = std::max(image.height / 2, 1u);
    ++drop;
  }
  image.levels.erase(image.levels.begin(), image.levels.begin() + std::ptrdiff_t(drop));
}

// `opacity`'s grey (an RGBA8 image's red) as `base`'s alpha (RGBA8), level by level, each read from
// the nearest texel of its level of the same width, or its largest
void takeAlpha(scene::Image& base, const scene::Image& opacity) {
  uint32_t width = base.width, height = base.height;
  for(std::vector<std::byte>& level : base.levels) {
    uint32_t                      fromWidth = opacity.width, fromHeight = opacity.height;
    const std::vector<std::byte>* from = &opacity.levels.front();
    for(uint32_t w = opacity.width, h = opacity.height; const auto& candidate : opacity.levels) {
      if(w == width && h == height) {
        from = &candidate, fromWidth = w, fromHeight = h;
        break;
      }
      w = std::max(w / 2, 1u), h = std::max(h / 2, 1u);
    }
    for(uint32_t y = 0; y < height; ++y)
      for(uint32_t x = 0; x < width; ++x) {
        const size_t sx = size_t(x) * fromWidth / width, sy = size_t(y) * fromHeight / height;
        level[(size_t(y) * width + x) * kRgba + kAlpha] = (*from)[(sy * fromWidth + sx) * kRgba];
      }
    width = std::max(width / 2, 1u), height = std::max(height / 2, 1u);
  }
}

// A path a script or a scene file names, as a library path: forward slashes, no leading one
std::string libraryPathOf(std::string_view path) {
  std::string out(path);
  std::ranges::replace(out, '\\', '/');
  out.erase(0, out.find_first_not_of('/'));
  return out;
}

// A library path as paths are told apart: lower case too (Windows' folders don't tell case apart, and
// DAZ's scripts and scene files write the same file either way)
std::string pathKey(std::string_view path) {
  std::string key = libraryPathOf(path);
  std::ranges::transform(key, key.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  return key;
}

// An add-on a character's post-load script loads (Genesis 9's eyes), and the material presets it puts
// on it, as library paths
struct Addon {
  std::string              file;
  std::vector<std::string> presets;
};

// The add-ons `duf`'s scene_post_load_script names (Character Addon Loader.dse's settings)
std::vector<Addon> addonsOf(const DsonFile& duf) {
  std::vector<Addon>   out;
  simdjson::dom::array extras;
  const auto           scene = member(duf.root(), "scene");
  const auto           extra = scene ? member(*scene, "extra") : std::nullopt;
  if(!extra || extra->get_array().get(extras) != simdjson::SUCCESS)
    return out;
  // settings nest as {"type": "settings", "value": {...}}
  const auto valueOf = [](std::optional<Element> e, std::string_view key) -> std::optional<Element> {
    const auto held = e ? member(*e, key) : std::nullopt;
    return held ? member(*held, "value") : std::nullopt;
  };
  for(const Element block : extras) {
    const auto            settings = member(block, "settings");
    simdjson::dom::object addons;
    if(const auto held = valueOf(settings, "PostLoadAddons"); !held || held->get_object().get(addons) != simdjson::SUCCESS)
      continue;
    for(const auto field : addons) {
      const auto value = member(field.value, "value");
      if(!value || textOf(*value, "AssetFile").empty())
        continue;
      Addon                 addon{.file = libraryPathOf(textOf(*value, "AssetFile"))};
      simdjson::dom::object presets;
      if(const auto held = valueOf(value, "Presets"); held && held->get_object().get(presets) == simdjson::SUCCESS)
        for(const auto preset : presets)
          if(const auto file = member(preset.value, "value"); file && !textOf(*file, "PresetFile").empty())
            addon.presets.push_back(libraryPathOf(textOf(*file, "PresetFile")));
      out.push_back(std::move(addon));
    }
  }
  return out;
}

// A texture a material reads: an image, or a base colour image with a cut-out's grey as its alpha
struct ImageKey {
  std::string path;     ///< empty: a white image under `opacity`
  std::string opacity;  ///< empty: none
  bool        srgb                               = true;
  auto        operator<=>(const ImageKey&) const = default;
};

// Where a material's texture reads an image yet to be decoded
struct PendingTexture {
  uint32_t material = 0;
  bool     normal   = false;  // the normal map, else the base colour
  ImageKey key;
};

class Builder {
public:
  Builder(AssetStore& store, const LoadOptions& options)
      : m_store(store)
      , m_options(options) {}

  LoadedAsset out;

  /// The .duf at `file`, the next item: each of its nodes' geometries, with the materials its scene
  /// gives them
  std::string addDuf(const std::string& file) {
    const auto duf = m_store.file(file);
    if(!duf)
      return duf.error();
    const auto scene = member((*duf)->root(), "scene");
    if(!scene)
      return std::format("{} holds no scene: an asset alone isn't loaded yet", file);
    // its materials, none when it has none (a default simdjson array can't be walked)
    std::vector<Element> materials;
    simdjson::dom::array nodes, list;
    if(const auto held = member(*scene, "materials"); held && held->get_array().get(list) == simdjson::SUCCESS)
      for(const Element material : list)
        materials.push_back(material);
    if(const auto held = member(*scene, "nodes"); !held || held->get_array().get(nodes) != simdjson::SUCCESS)
      return std::format("{} has no nodes", file);
    for(const Element node : nodes) {
      const std::string    name(textOf(node, "name", textOf(node, "id")));
      simdjson::dom::array geometries;
      if(const auto held = member(node, "geometries"); held && held->get_array().get(geometries) == simdjson::SUCCESS)
        for(const Element geometry : geometries)
          addGeometry(**duf, geometry, materials, name);
    }
    ++m_items;
    return {};
  }

  /// How many files have been read: the next one's item
  uint32_t items() const { return m_items; }
  /// Whether a node of that name came in with `item`
  bool hasNode(uint32_t item, std::string_view node) const {
    return std::ranges::any_of(m_surfaces, [&](const Surface& s) { return s.item == item && s.node == node; });
  }

  /// The material preset at `file` over the surfaces, `item` selected; one that lands on none is a note
  void addPreset(const std::string& file, uint32_t item) {
    const auto preset = m_store.file(libraryPathOf(file));
    if(!preset)
      return note(preset.error());
    if(applyPreset(m_store, **preset, m_surfaces, item).changed == 0)
      note(std::format("the material preset {} is for none of its surfaces", file));
  }

  /// Each surface's channels as the material the renderer draws, and the images it reads
  void lowerSurfaces() {
    for(const Surface& surface : m_surfaces) {
      const Lowered  lowered = lower(surface.channels, surface.group);
      const uint32_t index   = uint32_t(out.model.materials.size());
      out.model.materials.push_back(lowered.material);
      if(lowered.images.baseColor || lowered.images.opacity)
        m_textures.push_back(
            {.material = index,
             .key = {.path = lowered.images.baseColor.value_or(""), .opacity = lowered.images.opacity.value_or("")}});
      if(lowered.images.normal)
        m_textures.push_back({.material = index, .normal = true, .key = {.path = *lowered.images.normal, .srgb = false}});
    }
  }

  /// Decodes the images the materials read, beside each other, and points their textures at them
  void decodeImages() {
    std::map<ImageKey, std::future<std::expected<scene::Image, std::string>>> decoding;
    for(const PendingTexture& texture : m_textures)
      if(!decoding.contains(texture.key))
        decoding.emplace(texture.key, std::async(std::launch::async, [this, key = texture.key] { return decode(key); }));
    std::map<ImageKey, uint32_t> slot;
    for(auto& [key, future] : decoding) {
      auto image = future.get();
      if(!image) {
        out.notes.push_back(image.error());
        continue;
      }
      slot.emplace(key, uint32_t(out.model.images.size()));
      out.model.images.push_back(std::make_shared<const scene::Image>(std::move(*image)));
    }
    for(const PendingTexture& texture : m_textures) {
      scene::Material& material = out.model.materials[texture.material];
      const auto       found    = slot.find(texture.key);
      (texture.normal ? material.normalTexture : material.baseColorTexture).image =
          found == slot.end() ? std::nullopt : std::optional<uint32_t>(found->second);
    }
  }

private:
  void note(std::string text) { out.notes.push_back(std::move(text)); }

  void addGeometry(const DsonFile& duf, Element instance, std::span<const Element> materials, const std::string& node) {
    const std::string instanceId(textOf(instance, "id"));
    const auto        ref = parseRef(textOf(instance, "url"), duf.name());
    if(!ref)
      return note(std::format("{}: geometry {} names no file", duf.name(), instanceId));
    const auto definition = m_store.resolve(*ref, "geometry_library");
    if(!definition)
      return note(definition.error());
    auto geometry = readGeometry(definition->entry, instanceId);
    if(!geometry)
      return note(geometry.error());

    // the scene's material for each of its groups, and the UV set the first of them reads by
    std::vector<std::optional<Element>> materialOf(geometry->groups.size());
    std::string                         uvSet;
    std::string                         uvSetFile = duf.name();
    for(const Element material : materials) {
      const auto on = parseRef(textOf(material, "geometry"), duf.name());
      if(!on || on->id != instanceId)
        continue;
      for(const std::string& group : stringsOf(member(material, "groups")))
        if(const auto at = std::ranges::find(geometry->groups, group);
           at != geometry->groups.end() && !materialOf[size_t(at - geometry->groups.begin())])
          materialOf[size_t(at - geometry->groups.begin())] = material;
      if(uvSet.empty())
        uvSet = textOf(material, "uv_set");
    }
    if(uvSet.empty()) {
      uvSet     = textOf(definition->entry, "default_uv_set");
      uvSetFile = definition->file->name();
    }
    std::optional<UvSet> uvs;
    if(const auto uvRef = parseRef(uvSet, uvSetFile)) {
      if(const auto found = m_store.resolve(*uvRef, "uv_set_library"))
        uvs = readUvSet(found->entry);
      else
        note(found.error());
    }

    const TriangleMesh mesh = triangulate(geometry->mesh, uvs ? &*uvs : nullptr, geometry->groups.size(), kMetresPerCentimetre);
    if(std::ranges::all_of(mesh.groups, [](const std::vector<uint32_t>& g) { return g.empty(); }))
      return note(std::format("{}: geometry {} has no polygons in its material groups", duf.name(), instanceId));
    const auto set = uint32_t(out.model.vertices.size());
    out.model.vertices.push_back({.vertices = mesh.vertices});
    for(size_t g = 0; g < mesh.groups.size(); ++g) {
      if(mesh.groups[g].empty())
        continue;
      const uint32_t part = uint32_t(out.model.parts.size());
      out.model.parts.push_back(
          {.vertices = set, .indices = mesh.groups[g], .material = surfaceFor(duf, materialOf[g], geometry->groups[g], node)});
      out.model.placements.push_back({.part = part, .node = 0});
    }
  }

  // A group's surface, the material its part draws with once lowered: its definition's channels,
  // then the scene's over them
  uint32_t surfaceFor(const DsonFile& duf, std::optional<Element> instance, const std::string& group, const std::string& node) {
    Surface surface{.item = m_items, .node = node, .group = group};
    if(instance) {
      if(const auto ref = parseRef(textOf(*instance, "url"), duf.name())) {
        if(const auto definition = m_store.resolve(*ref, "material_library")) {
          surface.channels.take(definition->entry, *definition->file);
          surface.shader = shaderOf(definition->entry);
        } else
          note(definition.error());
      }
      surface.channels.take(*instance, duf);
      if(std::string shader = shaderOf(*instance); !shader.empty())
        surface.shader = std::move(shader);
    }
    m_surfaces.push_back(std::move(surface));
    return uint32_t(m_surfaces.size() - 1);
  }

  // An image file from the library, decoded, all its levels
  std::expected<scene::Image, std::string> readFile(const std::string& path, bool srgb) const {
    const auto file = m_store.library().find(path);
    if(!file)
      return std::unexpected(std::format("{} isn't in the content library", path));
    const core::MappedFile mapped = core::MappedFile::open(*file);
    if(!mapped.ok())
      return std::unexpected(mapped.error());
    io::DecodedImage decoded = io::decodeImage(mapped.bytes(), srgb);
    if(!decoded.ok())
      return std::unexpected(std::format("{}: {}", path, decoded.error));
    return std::move(decoded.image);
  }

  // The image a channel reads, its levels from the largest kept down: a file, or a layered image
  // (libraryImage()'s "layered:<file>#<id>") composited
  std::expected<scene::Image, std::string> read(const std::string& path, bool srgb) const {
    if(!path.starts_with(kLayeredImage)) {
      auto image = readFile(path, srgb);
      if(image)
        keepUpTo(*image, m_options.maxTextureSize);
      return image;
    }
    const std::string_view where = std::string_view(path).substr(kLayeredImage.size());
    const size_t           hash  = where.rfind('#');
    const auto             file  = m_store.file(std::string(where.substr(0, hash)));
    if(!file)
      return std::unexpected(file.error());
    const auto entry = (*file)->entry(where.substr(hash + 1), "image_library");
    if(!entry)
      return std::unexpected(std::format("{} has no image {}", (*file)->name(), where.substr(hash + 1)));
    return composite(layeredImage(*entry), m_options.maxTextureSize, srgb,
                     [this](const std::string& layer, bool colour) { return readFile(layer, colour); });
  }

  std::expected<scene::Image, std::string> decode(const ImageKey& key) const {
    std::optional<scene::Image> opacity;
    if(!key.opacity.empty()) {
      auto read = this->read(key.opacity, false);
      if(!read)
        return std::unexpected(read.error());
      opacity = std::move(*read);
    }
    if(key.path.empty()) {  // a cut-out alone: white, its grey the alpha
      scene::Image white = *opacity;
      for(std::vector<std::byte>& level : white.levels)
        for(size_t t = 0; t < level.size(); t += kRgba)
          std::fill_n(level.begin() + std::ptrdiff_t(t), kAlpha, kWhite);
      takeAlpha(white, *opacity);
      return white;
    }
    auto image = read(key.path, key.srgb);
    if(image && opacity)
      takeAlpha(*image, *opacity);
    return image;
  }

  AssetStore&                 m_store;
  LoadOptions                 m_options;
  uint32_t                    m_items = 0;  // files read
  std::vector<Surface>        m_surfaces;   // a part's material is its index here
  std::vector<PendingTexture> m_textures;
};
}  // namespace

std::expected<LoadedAsset, std::string> loadAsset(AssetStore& store, const AssetRequest& request, const LoadOptions& options) {
  const std::string& asset = request.asset;
  Builder            builder(store, options);
  builder.out.model.name = std::filesystem::path(std::u8string(asset.begin(), asset.end())).stem().string();
  builder.out.model.nodes.push_back({.name = builder.out.model.name});
  if(std::string error = builder.addDuf(asset); !error.empty())
    return std::unexpected(std::move(error));
  // a file of several items (an outfit, a hair and its parts) is listed once an item: it is read once
  std::map<std::string, uint32_t> itemOf = {{pathKey(asset), 0}};
  for(const WornItem& worn : request.worn) {
    const std::string key = pathKey(worn.asset);
    if(itemOf.contains(key))
      continue;
    const uint32_t item = builder.items();
    if(std::string error = builder.addDuf(worn.asset); !error.empty())
      builder.out.notes.push_back(std::move(error));
    else
      itemOf.emplace(key, item);
  }

  // what the character's script puts on its add-ons: a brow style's own materials, then its own
  for(uint32_t item = 1; item < builder.items(); ++item)
    for(const std::string_view brows : {kCardBrows, kFiberBrows})
      if(builder.hasNode(item, brows))
        builder.addPreset(std::format("{}{} MAT.duf", kBrowMaterials, brows == kCardBrows ? "Card Eyebrows" : "Fiber Eyebrows"), item);
  if(const auto duf = store.file(asset))
    for(const Addon& addon : addonsOf(**duf))
      if(const auto worn = itemOf.find(pathKey(addon.file)); worn != itemOf.end())
        for(const std::string& preset : addon.presets)
          builder.addPreset(preset, worn->second);
  // each item's colour, once however often its file is listed
  std::vector<std::pair<uint32_t, std::string>> colored;
  for(const WornItem& worn : request.worn)
    if(const auto item = itemOf.find(pathKey(worn.asset)); item != itemOf.end() && !worn.color.empty()) {
      if(std::ranges::contains(colored, std::pair(item->second, worn.color)))
        continue;
      colored.emplace_back(item->second, worn.color);
      builder.addPreset(worn.color, item->second);
    }
  for(const std::string& preset : request.presets)
    builder.addPreset(preset, 0);

  builder.lowerSurfaces();
  builder.decodeImages();
  if(std::string problem = builder.out.model.firstProblem(); !problem.empty())
    return std::unexpected(std::format("{}: {}", asset, problem));
  return std::move(builder.out);
}

}  // namespace fv::daz
