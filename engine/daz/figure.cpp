#include "engine/daz/figure.hpp"

#include "engine/core/mapped_file.hpp"
#include "engine/daz/follow.hpp"
#include "engine/daz/layered.hpp"
#include "engine/daz/material.hpp"
#include "engine/daz/mesh.hpp"
#include "engine/daz/morph.hpp"
#include "engine/daz/preset.hpp"
#include "engine/io/image_decode.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <glm/gtc/matrix_transform.hpp>

#include <cctype>
#include <future>
#include <map>
#include <optional>
#include <unordered_map>
#include <span>

namespace fv::daz {

namespace {
// DSON's lengths are centimetres; the scene's are metres
constexpr float kMetresPerCentimetre = 0.01f;
// a set of a vertex's influences: glTF's JOINTS_n and WEIGHTS_n hold four
constexpr size_t kInfluencesASet = 4;
// where a figure's morphs are, beside its .dsf, and the property formulas name a dial's value by
constexpr std::string_view kMorphsFolder = "Morphs";
constexpr std::string_view kDialValue    = "value";
// a dial nearer nothing than this moves nothing to see: a hundredth of a millimetre of a 10 cm delta
constexpr float kLeastDialValue = 1e-4f;
// what an item's copy of a body's dial has after its name in place of the dial's own tag
// ("RKS_Leyla_Head-0xa749f78" on the body, "-0xa749f80" on the eyes)
constexpr std::string_view kHexTag = "-0x";
// what the store keeps a mesh's binding to a body under, before the two geometries
constexpr std::string_view kBindingKey = "bound:";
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
    // the dials the asset's scene sets (a character's shape), by the id their files give them
    simdjson::dom::array modifiers;
    if(const auto held = member(*scene, "modifiers"); m_items == 0 && held && held->get_array().get(modifiers) == simdjson::SUCCESS)
      for(const Element modifier : modifiers)
        if(const auto channel = member(modifier, "channel")) {
          const std::string_view url = textOf(modifier, "url");
          m_dials.emplace_back(decodeUri(url.substr(url.find('#') + 1)),
                               float(numberOf(*channel, "current_value", numberOf(*channel, "value"))));
        }
    for(const Element node : nodes) {
      const std::string name(textOf(node, "name", textOf(node, "id")));
      // a figure's skeleton comes with its node; the asset's own bones keep the channels its scene sets
      std::shared_ptr<const Skeleton> skeleton;
      if(const auto ref = parseRef(textOf(node, "url"), (*duf)->name()))
        if(const auto definition = m_store.resolve(*ref, "node_library")) {
          if(textOf(definition->entry, "type") == "figure")
            skeleton = skeletonOf(*definition->file);
          if(m_items == 0 && m_rig)
            if(const auto bone = m_rig->find(ref->id))
              takeChannels(node, m_rig->bones[*bone].channels);
        }
      simdjson::dom::array geometries;
      if(const auto held = member(node, "geometries"); held && held->get_array().get(geometries) == simdjson::SUCCESS)
        for(const Element geometry : geometries)
          addGeometry(**duf, geometry, materials, name, skeleton.get());
    }
    ++m_items;
    return {};
  }

  /// The skeleton's pose: each bone's channels as the files set them, `values` over them, then its
  /// formulas; the model's nodes at rest, and the pose, one a node
  void shapeAndPose(const AssetRequest& request) {
    if(!m_rig)
      return;
    std::vector<BoneChannels> channels;
    for(const Bone& bone : m_rig->bones)
      channels.push_back(bone.channels);
    size_t unknown = 0;
    for(const PoseValue& value : request.pose) {
      const auto bone = m_rig->find(value.bone);
      float*     to   = bone ? channels[*bone].at(value.motion, value.axis) : nullptr;
      if(to)
        *to = value.value;
      else
        ++unknown;
    }
    if(unknown > 0)
      note(std::format("{} of its pose's values are for bones or channels it hasn't", unknown));
    if(m_rig->unread > 0)
      note(std::format("{} of its skeleton's formulas aren't evaluated yet", m_rig->unread));

    // every channel: the bones', and the dials of its Morphs folder at their own values, the files'
    // and the request's over them; and the formulas over them all
    ChannelValues values;
    for(const Formula& formula : m_rig->formulas)
      values.add(formula);
    giveOwn(*m_rig, channels, values);
    std::shared_ptr<const MorphIndex> morphs;
    if(!m_morphFolder.empty()) {
      morphs = indexMorphs(m_store, m_morphFolder);
      for(const MorphDial& dial : morphs->dials) {
        const ChannelKey key = channelKey(dial.id, kDialValue);
        values.setOwn(key, dial.value);
        if(dial.limits)
          values.setLimits(key, dial.limits->first, dial.limits->second);
      }
      for(const Formula& formula : morphs->formulas)
        values.add(formula);
    }
    for(const auto& [id, value] : m_dials)
      values.setOwn(channelKey(id, kDialValue), value);
    std::vector<std::string> unknownDials;
    for(const auto& [name, value] : request.morphs) {
      if(const MorphDial* dial = morphs ? morphs->find(name) : nullptr)
        values.setOwn(channelKey(dial->id, kDialValue), value);
      else
        unknownDials.push_back(name);
    }
    if(!unknownDials.empty())
      note(std::format("its morphs {} aren't in its Morphs folder", unknownDials.front())
           + (unknownDials.size() > 1 ? std::format(" and {} more", unknownDials.size() - 1) : ""));

    // its shape: each of its meshes moved by its dials' deltas, its joints by their formulas, and
    // what it wears fitted to it
    if(morphs)
      shape(*morphs, values);
    moveJoints(*m_rig, values);
    fit();
    restAgain();
    const std::vector<glm::mat4> locals = boneLocals(*m_rig, drivenChannels(*m_rig, values), kMetresPerCentimetre);
    out.pose                            = {out.model.nodes[0].local};
    out.pose.insert(out.pose.end(), locals.begin(), locals.end());
  }

  // The figure's own meshes, each moved by the deltas of each dial for a mesh of its size, times the
  // dial's value, and made into triangles again
  void shape(const MorphIndex& morphs, ChannelValues& values) {
    // the dials that move anything, and their weights
    for(const MorphDial& dial : morphs.dials)
      if(dial.vertexCount > 0)
        if(const float weight = values.value(channelKey(dial.id, kDialValue)); std::abs(weight) >= kLeastDialValue)
          m_moving.emplace_back(&dial, weight);
    for(Shaped& shaped : m_shaped) {
      size_t moved = 0;
      for(const auto& [dial, weight] : m_moving) {
        if(dial->vertexCount != shaped.mesh.positions.size())
          continue;
        const auto deltas = readDeltas(m_store, *dial);
        if(!deltas) {
          note(deltas.error());
          continue;
        }
        for(const auto& [vertex, delta] : *deltas)
          shaped.mesh.positions[vertex] += weight * delta;
        ++moved;
      }
      out.shapedBy += moved;
      if(moved > 0)
        out.model.vertices[shaped.set].vertices =
            triangulate(shaped.mesh, shaped.uvs ? &*shaped.uvs : nullptr, shaped.groups, kMetresPerCentimetre).vertices;
    }
  }

  // What it wears fitted to its shape, as DAZ Studio's auto-follow fits it: each vertex bound to the
  // closest point of the body at rest (of its own limb), and moved as that point is by the body's
  // dials, but by the item's own copy of a dial where it has one (a character's head for her eyes);
  // a rigid group (an eyeball) as one block. An item's own bones (a skirt's) go where the body under
  // their joints does.
  void fit() {
    if(m_shaped.empty() || m_moving.empty())
      return;
    const Shaped&          body = m_shaped.front();
    std::vector<glm::vec3> shift(body.base.size());
    for(size_t v = 0; v < shift.size(); ++v)
      shift[v] = body.mesh.positions[v] - body.base[v];
    const std::vector<Limb> boneLimbs   = limbsOf(*m_rig);
    const auto              limbsOfMesh = [&](const std::vector<uint32_t>& strongest) {
      std::vector<Limb> limbs(strongest.size());
      for(size_t v = 0; v < limbs.size(); ++v)
        limbs[v] = boneLimbs[strongest[v]];
      return limbs;
    };
    const std::vector<Limb>       bodyLimbs = limbsOfMesh(body.strongest);
    const std::vector<glm::uvec3> triangles = trianglesOf(body.mesh);
    const SurfaceIndex            surface(body.base, triangles, bodyLimbs);

    for(Follower& follower : m_followers) {
      // what the body's dials move it by, but those it has its own copy of, which move it instead
      std::vector<glm::vec3> projected = shift;
      std::vector<glm::vec3> own(follower.mesh.positions.size(), glm::vec3(0.0f));
      const auto             copies = indexMorphs(m_store, follower.morphFolder);
      for(const auto& [dial, weight] : m_moving) {
        const MorphDial* copy = dial->vertexCount == shift.size() ? copyOf(*copies, *dial) : nullptr;
        if(!copy || copy->vertexCount != own.size())
          continue;
        const auto mine = readDeltas(m_store, *copy), theirs = readDeltas(m_store, *dial);
        if(!mine || !theirs) {
          note(mine ? theirs.error() : mine.error());
          continue;
        }
        for(const auto& [vertex, delta] : *mine)
          own[vertex] += weight * delta;
        for(const auto& [vertex, delta] : *theirs)
          projected[vertex] -= weight * delta;
        ++out.shapedBy;
      }
      const auto binding =
          m_store.remember<std::vector<SurfacePoint>>(std::format("{}{}|{}", kBindingKey, body.geometry, follower.geometry), [&] {
            return std::make_shared<const std::vector<SurfacePoint>>(
                bindToSurface(surface, follower.mesh.positions, limbsOfMesh(follower.strongest)));
          });
      std::vector<glm::vec3> followed(own.size());
      for(size_t v = 0; v < followed.size(); ++v)
        followed[v] = moveOf((*binding)[v], projected);
      if(follower.rigidity)
        holdRigid(*follower.rigidity, followed);
      for(size_t v = 0; v < followed.size(); ++v)
        follower.mesh.positions[v] += followed[v] + own[v];
      out.model.vertices[follower.set].vertices =
          triangulate(follower.mesh, follower.uvs ? &*follower.uvs : nullptr, follower.groups, kMetresPerCentimetre).vertices;
      ++out.fitted;
    }

    std::vector<glm::vec3> joints;
    std::vector<Limb>      jointLimbs;
    for(size_t b = m_figureBones; b < m_rig->bones.size(); ++b) {
      joints.push_back(m_rig->bones[b].center);
      jointLimbs.push_back(boneLimbs[b]);
    }
    const std::vector<SurfacePoint> under = bindToSurface(surface, joints, jointLimbs);
    for(size_t k = 0; k < under.size(); ++k)
      m_rig->bones[m_figureBones + k].center += moveOf(under[k], shift);
  }

  // An item's own copy of a body's dial, which DAZ's tools give the dial's name and a tag of its own
  // (kHexTag), in a file of the dial's name
  static const MorphDial* copyOf(const MorphIndex& copies, const MorphDial& dial) {
    if(const MorphDial* found = copies.find(dial.id))
      return found;
    if(const size_t tag = dial.id.rfind(kHexTag); tag != std::string::npos)
      if(const MorphDial* found = copies.find(std::string_view(dial.id).substr(0, tag)))
        return found;
    return dial.name.empty() ? nullptr : copies.find(dial.name);
  }

  // The skeleton's rest where its joints have moved: each bone's node in its parent, and every skin
  // bound at its joints' centres, its meshes having been shaped or fitted to them
  void restAgain() {
    for(size_t b = 0; b < m_rig->bones.size(); ++b) {
      const Bone&     bone         = m_rig->bones[b];
      const glm::vec3 parent       = bone.parent ? m_rig->bones[*bone.parent].center : glm::vec3(0.0f);
      out.model.nodes[b + 1].local = glm::translate(glm::mat4(1.0f), (bone.center - parent) * kMetresPerCentimetre);
    }
    for(scene::Skin& skin : out.model.skins)
      for(size_t j = 0; j < skin.joints.size(); ++j)
        skin.inverseBinds[j] = glm::translate(glm::mat4(1.0f), -m_rig->bones[skin.joints[j] - 1].center * kMetresPerCentimetre);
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

  // The skeleton `file`'s node_library defines, read once; the first is the model's
  std::shared_ptr<const Skeleton> skeletonOf(const DsonFile& file) {
    auto& cached = m_skeletons[file.name()];
    if(!cached)
      if(auto read = readSkeleton(file))
        cached = std::make_shared<const Skeleton>(std::move(*read));
    if(cached && !m_rig) {
      m_rig         = *cached;
      m_rigSource   = cached.get();
      m_figureBones = m_rig->bones.size();
      for(size_t b = 0; b < m_rig->bones.size(); ++b)
        addBoneNode(uint32_t(b));
      // its morphs: the Morphs folder beside its .dsf
      const std::filesystem::path figure(std::u8string(file.name().begin(), file.name().end()));
      const std::u8string         folder = (figure.parent_path() / kMorphsFolder).generic_u8string();
      m_morphFolder                      = std::string(folder.begin(), folder.end());
    }
    return cached;
  }

  // A model node for the rig's bone `b`, at rest in its parent (the model's root for the figure)
  void addBoneNode(uint32_t b) {
    const Bone&     bone   = m_rig->bones[b];
    const glm::vec3 parent = bone.parent ? m_rig->bones[*bone.parent].center : glm::vec3(0.0f);
    out.model.nodes.push_back({.name   = bone.id,
                               .parent = bone.parent ? *bone.parent + 1 : 0,
                               .local = glm::translate(glm::mat4(1.0f), (bone.center - parent) * kMetresPerCentimetre)});
  }

  // The rig's bone that an item's bone `b` moves with: the figure's of its id or name; the figure
  // itself for the item's root; else the item's own, added under the one its parent moves with
  uint32_t follow(const Skeleton& item, uint32_t b) {
    const Bone& bone = item.bones[b];
    if(const auto found = m_rig->find(bone.id))
      return *found;
    if(!bone.parent)
      return 0;
    Bone own   = bone;
    own.parent = follow(item, *bone.parent);
    m_rig->bones.push_back(std::move(own));
    const auto added = uint32_t(m_rig->bones.size() - 1);
    addBoneNode(added);
    return added;
  }

  // The skin a geometry's vertices are posed by, from its node weights: one a vertex set's vertex
  // (its polygon mesh's position's), each bone the rig's it follows; a vertex no bone holds goes with
  // the figure
  // @return each of the polygon mesh's positions' strongest bone, the rig's
  std::vector<uint32_t> addSkin(const SkinWeights& weights, const Skeleton& item, const TriangleMesh& mesh, scene::ModelVertices& set) {
    scene::Skin                            skin;
    std::unordered_map<uint32_t, uint16_t> jointOf;  // by rig bone
    const auto                             joint = [&](uint32_t bone) {
      const auto [at, added] = jointOf.try_emplace(bone, uint16_t(skin.joints.size()));
      if(added) {
        skin.joints.push_back(bone + 1);
        skin.inverseBinds.push_back(glm::translate(glm::mat4(1.0f), -m_rig->bones[bone].center * kMetresPerCentimetre));
      }
      return at->second;
    };
    // each of the skin's joints as the rig's bone
    std::vector<std::optional<uint32_t>> rigBone;
    for(const std::string& id : weights.joints) {
      const auto own = item.find(id);
      rigBone.push_back(own ? std::optional(follow(item, *own)) : m_rig->find(id));
    }
    std::vector<std::vector<std::pair<uint16_t, float>>> ofVertex(mesh.positionOf.size());
    size_t                                               widest = 1;
    for(size_t v = 0; v < ofVertex.size(); ++v) {
      float sum = 0.0f;
      for(const auto& [j, weight] : weights.ofVertex[mesh.positionOf[v]])
        if(rigBone[j]) {
          ofVertex[v].emplace_back(joint(*rigBone[j]), weight);
          sum += weight;
        }
      if(sum <= 0.0f)
        ofVertex[v] = {{joint(0), 1.0f}};
      std::ranges::sort(ofVertex[v], std::ranges::greater{}, &std::pair<uint16_t, float>::second);
      widest = std::max(widest, ofVertex[v].size());
    }
    // four a set, the strongest first
    const size_t sets = (widest + kInfluencesASet - 1) / kInfluencesASet;
    set.influences.assign(sets, scene::Influences{.joints = std::vector<glm::u16vec4>(ofVertex.size(), glm::u16vec4(0)),
                                                  .weights = std::vector<glm::vec4>(ofVertex.size(), glm::vec4(0.0f))});
    for(size_t v = 0; v < ofVertex.size(); ++v)
      for(size_t k = 0; k < ofVertex[v].size(); ++k) {
        set.influences[k / kInfluencesASet].joints[v][glm::length_t(k % kInfluencesASet)]  = ofVertex[v][k].first;
        set.influences[k / kInfluencesASet].weights[v][glm::length_t(k % kInfluencesASet)] = ofVertex[v][k].second;
      }
    if(!weights.dualQuaternion.empty())
      for(const uint32_t position : mesh.positionOf)
        set.dualQuaternion.push_back(weights.dualQuaternion[position]);
    set.skin = uint32_t(out.model.skins.size());
    out.model.skins.push_back(std::move(skin));

    std::vector<uint32_t> strongest(weights.ofVertex.size(), 0);
    for(size_t p = 0; p < strongest.size(); ++p) {
      float most = 0.0f;
      for(const auto& [j, weight] : weights.ofVertex[p])
        if(rigBone[j] && weight > most) {
          most         = weight;
          strongest[p] = *rigBone[j];
        }
    }
    return strongest;
  }

  void addGeometry(const DsonFile& duf, Element instance, std::span<const Element> materials, const std::string& node, const Skeleton* skeleton) {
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
    // a figure's mesh: the rig's own, which its dials shape, or one that follows it, fitted to its shape
    if(skeleton && m_rig) {
      std::vector<uint32_t> strongest(geometry->mesh.positions.size(), 0);
      if(const auto weights = readSkin(*definition->file, ref->id, geometry->mesh.positions.size()))
        strongest = addSkin(*weights, *skeleton, mesh, out.model.vertices.back());
      std::string key = std::format("{}#{}", definition->file->name(), ref->id);
      if(skeleton == m_rigSource)
        m_shaped.push_back({.set       = set,
                            .mesh      = geometry->mesh,
                            .uvs       = uvs,
                            .groups    = geometry->groups.size(),
                            .base      = geometry->mesh.positions,
                            .strongest = std::move(strongest),
                            .geometry  = std::move(key)});
      else {
        const std::filesystem::path file(std::u8string(definition->file->name().begin(), definition->file->name().end()));
        const std::u8string folder = (file.parent_path() / kMorphsFolder).generic_u8string();
        m_followers.push_back({.set         = set,
                               .mesh        = geometry->mesh,
                               .uvs         = uvs,
                               .groups      = geometry->groups.size(),
                               .strongest   = std::move(strongest),
                               .rigidity    = readRigidity(definition->entry, geometry->mesh.positions.size()),
                               .morphFolder = std::string(folder.begin(), folder.end()),
                               .geometry    = std::move(key)});
      }
    }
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

  AssetStore& m_store;
  LoadOptions m_options;
  // the model's skeleton (a model node a bone, after its root): the first figure's, with the bones of
  // what it wears that it hasn't; and each file's own, read once
  // the figure's skeleton: the first file's, its bones first and then what its items bring of their own
  std::optional<Skeleton>                                m_rig;
  const Skeleton*                                        m_rigSource   = nullptr;  // of m_skeletons
  size_t                                                 m_figureBones = 0;
  std::map<std::string, std::shared_ptr<const Skeleton>> m_skeletons;
  // its morphs: the folder they're in, the dials the asset's scene sets, those that move its meshes, and
  // the meshes they shape (the first is its body) or fit (what it wears)
  struct Shaped {
    uint32_t               set = 0;
    PolygonMesh            mesh;
    std::optional<UvSet>   uvs;
    size_t                 groups = 0;
    std::vector<glm::vec3> base;       // its positions at rest, unshaped
    std::vector<uint32_t>  strongest;  // each position's strongest bone
    std::string            geometry;   // its definition's file and id
  };
  struct Follower {
    uint32_t                set = 0;
    PolygonMesh             mesh;
    std::optional<UvSet>    uvs;
    size_t                  groups = 0;
    std::vector<uint32_t>   strongest;
    std::optional<Rigidity> rigidity;
    std::string             morphFolder;  // where its own copies of the body's dials would be
    std::string             geometry;
  };
  std::string                                     m_morphFolder;
  std::vector<std::pair<std::string, float>>      m_dials;
  std::vector<std::pair<const MorphDial*, float>> m_moving;
  std::vector<Shaped>                             m_shaped;
  std::vector<Follower>                           m_followers;
  uint32_t                                        m_items = 0;  // files read
  std::vector<Surface>                            m_surfaces;   // a part's material is its index here
  std::vector<PendingTexture>                     m_textures;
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

  builder.shapeAndPose(request);
  builder.lowerSurfaces();
  builder.decodeImages();
  if(std::string problem = builder.out.model.firstProblem(); !problem.empty())
    return std::unexpected(std::format("{}: {}", asset, problem));
  return std::move(builder.out);
}

}  // namespace fv::daz
