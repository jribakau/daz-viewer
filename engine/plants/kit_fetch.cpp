// The kit fetched (kit_fetch.hpp): the old app's backdrop_kit.rs, its lists and its steps kept.

#include "engine/plants/kit_fetch.hpp"

#include "engine/core/mapped_file.hpp"
#include "engine/io/image_decode.hpp"
#include "engine/io/image_write.hpp"

#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party
#include <nvimageformats/nv_ktx.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <map>
#include <set>

namespace fv::plants {

namespace {

using Json  = nlohmann::json;
using Clock = std::chrono::steady_clock;

// ---- what the kit holds (the old app's lists, RECIPE 11)

/// A plant's leaves: what they reflect, as a multiple of their colour map (linear), and whether they pass
/// as much on to the far side. Measured by the old app against an 18% grey ball in the same sun: the
/// meadow's grass as Poly Haven has it reflected 3.4%, 2.4 stops under the ball, where a real meadow is
/// about a stop under; with these it is 7.4% seen steeply and 8.6% along the ground.
struct Leaf {
  std::array<double, 3> colour;
  bool                  through;
};
constexpr Leaf kGrass{{1.35, 2.0, 2.1}, true};
constexpr Leaf kFern{{1.2, 1.5, 1.7}, true};
constexpr Leaf kBush{{0.8, 1.3, 1.0}, true};
constexpr Leaf kNeedles{{0.8, 1.12, 1.0}, false};
/// A leafy tree's leaves: their map is already what the bushes' come to, and only the light they pass on
/// is added
constexpr Leaf kLeaves{{1.0, 1.0, 1.0}, true};

struct Plant {
  const char* role;
  const char* asset;
  uint64_t    heaviest;  // triangles: a variant of the file with more is left out (0: all are kept)
  uint64_t    lightest;  // and one with fewer (0: none is)
  const Leaf* leaf;      // what its leaves (its alpha-tested materials) are made, when anything
  bool        mature;    // fetched only for Mature woods: heavy, and of no use without it
};
/// 1K maps: a model's textures are held whole, and a backdrop is seen from metres away
constexpr char kPlantMaps[] = "1k";
// (a tree's heaviest: three young firs of 6 to 9 m, 0.4 to 0.7M triangles each; the grown fir's 14 m tree
// of 2.3M without its 4.2M variant or its bare pole; the 7 m pine of three; a thorn tree's two lighter)
constexpr uint64_t kTreeHeaviest = 1000000, kGrownHeaviest = 3000000, kGrownLightest = 1000000, kPineHeaviest = 1600000,
                   kThornHeaviest       = 250000;
constexpr std::array<Plant, 31> kPlants = {{
    {"grass", "grass_medium_01", 0, 0, &kGrass, false},
    {"flower", "dandelion_01", 0, 0, nullptr, false},
    {"flower", "celandine_01", 0, 0, nullptr, false},
    {"sapling", "fir_sapling", 0, 0, &kNeedles, false},
    {"tree", "fir_sapling_medium", kTreeHeaviest, 0, &kNeedles, false},
    {"grown", "fir_tree_01", kGrownHeaviest, kGrownLightest, &kNeedles, true},
    {"fern", "fern_02", 0, 0, &kFern, false},
    {"shrub", "shrub_02", 0, 0, &kBush, false},
    {"rock", "rock_moss_set_01", 0, 0, nullptr, false},
    {"rock", "rock_moss_set_02", 0, 0, nullptr, false},
    {"stump", "tree_stump_01", 0, 0, nullptr, false},
    {"stump", "tree_stump_02", 0, 0, nullptr, false},
    {"log", "dead_tree_trunk", 0, 0, nullptr, false},
    {"log", "dry_branches_medium_01", 0, 0, nullptr, false},
    {"broadleaf", "island_tree_01", 0, 0, &kLeaves, false},
    {"broadleaf", "island_tree_02", 0, 0, &kLeaves, false},
    {"pine", "pine_sapling_medium", kPineHeaviest, 0, &kNeedles, false},
    {"drytree", "quiver_tree_01", 0, 0, nullptr, false},
    {"drytree", "quiver_tree_02", 0, 0, nullptr, false},
    {"drytree", "dead_quiver_trunk", 0, 0, nullptr, false},
    {"drytree", "searsia_burchellii", kThornHeaviest, 0, nullptr, false},
    {"drybush", "searsia_lucida", 0, 0, nullptr, false},
    {"drybush", "othonna_cerarioides", 0, 0, nullptr, false},
    {"drybush", "wild_rooibos_bush", 0, 0, nullptr, false},
    {"drybush", "cheiridopsis_succulent", 0, 0, nullptr, false},
    {"boulder", "namaqualand_boulder_02", 0, 0, nullptr, false},
    {"boulder", "namaqualand_boulder_03", 0, 0, nullptr, false},
    {"boulder", "namaqualand_boulder_04", 0, 0, nullptr, false},
    {"boulder", "namaqualand_boulder_05", 0, 0, nullptr, false},
    {"boulder", "namaqualand_boulder_06", 0, 0, nullptr, false},
    {"boulder", "boulder_01", 0, 0, nullptr, false},
}};

/// A ground only a planet has: its maps and how far a repeat reaches (a cliff's face laid half as large
/// again as its 2.7 m, a beach, snow, the dry lands' stony earth, the tundra's soil and stones, a river's
/// pebbles, a bridge's weathered concrete)
struct Layer {
  const char* kind;
  const char* asset;
  double      tile;
};
constexpr std::array<Layer, 7> kLayers = {{
    {"rock", "rock_face_03", 4.0},
    {"sand", "sand_03", 2.0},
    {"snow", "snow_02", 2.0},
    {"dry", "dry_ground_rocks", 4.0},
    {"stony", "rocks_ground_02", 2.0},
    {"pebbles", "ganges_river_pebbles", 2.2},
    {"concrete", "concrete_wall_006", 3.0},
}};

/// A backdrop's ground: what its map's colour is multiplied by (linear), that in its drier drifts and where
/// the far ground is a wood, and what the land reflects from afar (the old app's matched values)
struct Ground {
  const char*           kind;
  const char*           asset;
  double                tile;
  std::array<double, 3> tint, tintDry, tintWoods, albedo;
};
constexpr char                  kGroundMaps[] = "2k";
constexpr std::array<Ground, 2> kGrounds      = {{
    {"meadow", "grass_ground", 2.5, {0.17, 0.565, 0.158}, {0.23, 0.52, 0.165}, {0.16, 0.36, 0.17}, {0.03, 0.058, 0.013}},
    {"forest", "forrest_ground_03", 2.0, {0.16, 0.22, 0.235}, {0.13, 0.27, 0.17}, {0.1, 0.23, 0.17}, {0.04, 0.052, 0.022}},
}};
/// The ground maps fetched, by their names in Poly Haven's lists and the kit's
constexpr std::array<std::pair<const char*, const char*>, 3> kGroundMapNames = {
    {{"Diffuse", "diffuse"}, {"nor_gl", "normal"}, {"arm", "arm"}}};

/// The most a JSON answer is read to, bytes
constexpr size_t kMostJson = size_t(64) << 20;
/// HTTP's answers
constexpr int kHttpOk = 200, kHttpPartial = 206;
/// An alpha-tested material's cut-off, glTF's
constexpr double kAlphaCutoff = 0.5;
/// A leaf that passes light on passes this share of it (KHR_materials_diffuse_transmission), both halves
/// twice its colour
constexpr double kPassedShare = 0.5, kPassedGain = 2.0;

// ---- glTF helpers

const Json& listOf(const Json& gltf, const char* key) {
  static const Json kNone = Json::array();
  const auto        found = gltf.find(key);
  return found != gltf.end() && found->is_array() ? *found : kNone;
}

std::optional<size_t> indexOf(const Json& v) {
  return v.is_number_unsigned() ? std::optional<size_t>(v.get<size_t>()) : std::nullopt;
}

/// Calls `f` on every `key` entry that holds a number, however deep in `v`
void eachIndex(Json& v, const char* key, const std::function<void(Json&)>& f) {
  if(v.is_object()) {
    for(auto it = v.begin(); it != v.end(); ++it) {
      if(it.key() == key && it->is_number_unsigned())
        f(*it);
      else
        eachIndex(*it, key, f);
    }
  } else if(v.is_array())
    for(Json& child : v)
      eachIndex(child, key, f);
}

uint64_t trianglesOf(const Json& gltf, const Json& mesh) {
  uint64_t total = 0;
  for(const Json& p : listOf(mesh, "primitives")) {
    std::optional<size_t> accessor;
    if(p.contains("indices"))
      accessor = indexOf(p["indices"]);
    else if(p.contains("attributes") && p["attributes"].contains("POSITION"))
      accessor = indexOf(p["attributes"]["POSITION"]);
    const Json& accessors = listOf(gltf, "accessors");
    if(accessor && *accessor < accessors.size() && accessors[*accessor].contains("count"))
      total += accessors[*accessor]["count"].get<uint64_t>() / 3;
  }
  return total;
}

/// Drops the entries of `gltf[key]` not in `keep`; answers where each old index went
std::vector<std::optional<size_t>> compact(Json& gltf, const char* key, const std::set<size_t>& keep) {
  if(!gltf.contains(key) || !gltf[key].is_array())
    return {};
  Json&                              items = gltf[key];
  std::vector<std::optional<size_t>> map(items.size());
  Json                               kept = Json::array();
  for(size_t at = 0; at < items.size(); at++)
    if(keep.contains(at)) {
      map[at] = kept.size();
      kept.push_back(std::move(items[at]));
    }
  items = std::move(kept);
  return map;
}

void remap(Json& v, const std::vector<std::optional<size_t>>& map) {
  if(const auto i = indexOf(v); i && *i < map.size() && map[*i])
    v = *map[*i];
}

// ---- what a fetch fetches

struct Fetch {
  std::string                                  url;
  std::filesystem::path                        to;
  std::optional<std::pair<uint64_t, uint64_t>> range;  // the bytes of the file to ask for, when not all of it
  uint64_t                                     bytes = 0;
};

struct Model {
  const Plant*          plant = nullptr;
  std::filesystem::path file;
  Json                  gltf;
  // (base colour, alpha map, merged) of each image that takes its alpha map in
  std::vector<std::array<std::filesystem::path, 3>> masks;
};

std::filesystem::path pathOf(const std::string& rel) {
  return std::filesystem::path(std::u8string(rel.begin(), rel.end()));
}

std::string relOf(const std::filesystem::path& dir, const std::filesystem::path& path) {
  const std::u8string rel = std::filesystem::relative(path, dir).generic_u8string();
  return std::string(rel.begin(), rel.end());
}

std::expected<Json, std::string> readJson(KitTransport& transport, const std::string& url) {
  std::string text;
  bool        tooLong = false;
  const auto  status  = transport.get(url, std::nullopt, [&](std::span<const char> piece) {
    if(text.size() + piece.size() > kMostJson) {
      tooLong = true;
      return false;
    }
    text.append(piece.begin(), piece.end());
    return true;
  });
  if(!status)
    return std::unexpected(std::format("No connection to Poly Haven ({})", status.error()));
  if(*status != kHttpOk)
    return std::unexpected(std::format("Poly Haven answered {}", *status));
  if(tooLong)
    return std::unexpected(std::format("{}: too long", url));
  Json j = Json::parse(text, nullptr, false);
  if(j.is_discarded())
    return std::unexpected(std::format("{}: not JSON", url));
  return j;
}

/// A file of Poly Haven's list: its link and size. A link elsewhere is refused.
std::expected<std::pair<std::string, uint64_t>, std::string> entryOf(const Json& v, const std::string& what) {
  if(!v.is_object() || !v.contains("url") || !v["url"].is_string() || !v["url"].get<std::string>().starts_with(kPolyHavenFiles))
    return std::unexpected(std::format("Poly Haven lists no {}", what));
  return std::pair(v["url"].get<std::string>(),
                   v.contains("size") && v["size"].is_number_unsigned() ? v["size"].get<uint64_t>() : 0);
}

/// A map of an asset's list (`key` compared without case), as `format` at `maps`
const Json* mapEntry(const Json& files, const std::string& key, const std::string& maps, const std::string& format) {
  if(!files.is_object())
    return nullptr;
  for(auto it = files.begin(); it != files.end(); ++it) {
    std::string k = it.key(), wanted = key;
    std::ranges::transform(k, k.begin(), [](char c) { return char(std::tolower(uint8_t(c))); });
    std::ranges::transform(wanted, wanted.begin(), [](char c) { return char(std::tolower(uint8_t(c))); });
    if(k != wanted)
      continue;
    if(it->contains(maps) && (*it)[maps].contains(format))
      return &(*it)[maps][format];
    return nullptr;
  }
  return nullptr;
}

std::expected<std::filesystem::path, std::string> nameOf(const std::string& url) {
  const std::string name = url.substr(url.find_last_of('/') + 1);
  if(!fetch::safeRelative(name))
    return std::unexpected(std::format("{}: not a file", url));
  return pathOf(name);
}

/// Points image `image` at `uri`, an image with the alpha in it, and makes the materials whose base colour
/// it is alpha-tested
void mask(Json& gltf, size_t image, const std::string& uri) {
  if(gltf.contains("images") && image < gltf["images"].size()) {
    gltf["images"][image]["uri"] = uri;
    gltf["images"][image].erase("mimeType");
  }
  std::set<size_t> textures;
  const Json&      list = listOf(gltf, "textures");
  for(size_t t = 0; t < list.size(); t++)
    if(list[t].contains("source") && indexOf(list[t]["source"]) == image)
      textures.insert(t);
  if(gltf.contains("materials"))
    for(Json& material : gltf["materials"]) {
      const auto base = material.contains("pbrMetallicRoughness") && material["pbrMetallicRoughness"].contains("baseColorTexture") ?
                            indexOf(material["pbrMetallicRoughness"]["baseColorTexture"].value("index", Json())) :
                            std::nullopt;
      if(base && textures.contains(*base)) {
        material["alphaMode"]   = "MASK";
        material["alphaCutoff"] = kAlphaCutoff;
      }
    }
}

/// Makes a blended material with nothing to blend solid: Poly Haven marks some leaves BLEND whose base
/// colour is a JPEG with no alpha map to go with it (a quiver tree's), and the renderer traces a blended
/// surface as one light may pass, at a cost on every ray that meets it
void solid(Json& gltf) {
  if(!gltf.contains("materials"))
    return;
  for(Json& material : gltf["materials"]) {
    double alpha = 1.0;
    if(material.contains("pbrMetallicRoughness") && material["pbrMetallicRoughness"].contains("baseColorFactor")
       && material["pbrMetallicRoughness"]["baseColorFactor"].size() > 3)
      alpha = material["pbrMetallicRoughness"]["baseColorFactor"][3].get<double>();
    if(material.value("alphaMode", std::string()) == "BLEND" && alpha >= 1.0)
      material["alphaMode"] = "OPAQUE";
  }
}

/// Makes the alpha-tested materials leaves: their colour multiplied, and with `through` as much light passed
/// on as reflected (KHR_materials_diffuse_transmission at a half, both halves twice the colour, the passed
/// light the colour map's too)
void leaves(Json& gltf, const Leaf& leaf) {
  const double gain = leaf.through ? kPassedGain : 1.0;
  bool         any  = false;
  if(!gltf.contains("materials"))
    return;
  for(Json& material : gltf["materials"]) {
    if(material.value("alphaMode", std::string()) != "MASK")
      continue;
    std::vector<double> was;
    if(material.contains("pbrMetallicRoughness") && material["pbrMetallicRoughness"].contains("baseColorFactor"))
      for(const Json& f : material["pbrMetallicRoughness"]["baseColorFactor"])
        was.push_back(f.get<double>());
    const auto at     = [&](size_t i) { return i < was.size() ? was[i] : 1.0; };
    const Json colour = {at(0) * leaf.colour[0] * gain, at(1) * leaf.colour[1] * gain, at(2) * leaf.colour[2] * gain};
    material["pbrMetallicRoughness"]["baseColorFactor"] = {colour[0], colour[1], colour[2], at(3)};
    if(leaf.through) {
      Json passed = {{"diffuseTransmissionFactor", kPassedShare}, {"diffuseTransmissionColorFactor", colour}};
      if(material["pbrMetallicRoughness"].contains("baseColorTexture"))
        passed["diffuseTransmissionColorTexture"] = material["pbrMetallicRoughness"]["baseColorTexture"];
      material["extensions"]["KHR_materials_diffuse_transmission"] = passed;
      any                                                          = true;
    }
  }
  if(any) {
    const Json name = "KHR_materials_diffuse_transmission";
    if(!gltf.contains("extensionsUsed"))
      gltf["extensionsUsed"] = Json::array();
    if(std::ranges::find(gltf["extensionsUsed"], name) == gltf["extensionsUsed"].end())
      gltf["extensionsUsed"].push_back(name);
  }
}

/// How a kit image is sampled, from the material slots that name it
enum class Sampled : uint8_t { Colour, Normal, Data };

/// Each image's use, by the material slots that name it through a texture (`*Texture`, at any depth,
/// extensions too): a normal map only when that is all it is, colour over data
std::vector<std::optional<Sampled>> imageUses(const Json& gltf) {
  std::vector<std::optional<Sampled>>    uses(listOf(gltf, "images").size());
  const Json&                            textures = listOf(gltf, "textures");
  const std::function<void(const Json&)> walk     = [&](const Json& v) {
    if(!v.is_object())
      return;
    for(auto it = v.begin(); it != v.end(); ++it) {
      if(it.key().ends_with("Texture") && it->is_object() && it->contains("index")) {
        const auto t = indexOf((*it)["index"]);
        if(t && *t < textures.size() && textures[*t].contains("source"))
          if(const auto image = indexOf(textures[*t]["source"]); image && *image < uses.size()) {
            const Sampled now = it.key() == "normalTexture" ? Sampled::Normal :
                                it.key().find("Color") != std::string::npos || it.key().starts_with("emissive") ?
                                                              Sampled::Colour :
                                                              Sampled::Data;
            std::optional<Sampled>& use = uses[*image];
            if(!use || *use == now)
              use = now;
            else if(*use == Sampled::Colour || now == Sampled::Colour)
              use = Sampled::Colour;
            else
              use = Sampled::Data;
          }
      }
      walk(*it);
    }
  };
  for(const Json& material : listOf(gltf, "materials"))
    walk(material);
  return uses;
}

/// One plant: its glTF read and made ready, and the files it needs added to `fetches`
std::expected<Model, std::string> planPlant(KitTransport&                transport,
                                            const std::filesystem::path& dir,
                                            const Plant&                 plant,
                                            std::vector<Fetch>&          fetches) {
  const auto files = readJson(transport, std::string(kPolyHavenApi) + plant.asset);
  if(!files)
    return std::unexpected(files.error());
  const Json* listed =
      files->contains("gltf") && (*files)["gltf"].contains(kPlantMaps) && (*files)["gltf"][kPlantMaps].contains("gltf") ?
          &(*files)["gltf"][kPlantMaps]["gltf"] :
          nullptr;
  const auto link = entryOf(listed ? *listed : Json(), std::format("glTF of {}", plant.asset));
  if(!link)
    return std::unexpected(link.error());
  const auto gltfRead = readJson(transport, link->first);
  if(!gltfRead)
    return std::unexpected(gltfRead.error());
  Json        gltf             = *gltfRead;
  std::string text             = gltf.dump();
  const auto  range            = fetch::trim(text, plant.heaviest, plant.lightest);
  gltf                         = Json::parse(text);
  const auto            folder = dir / plant.asset;
  std::set<std::string> buffers;
  for(const Json& b : listOf(gltf, "buffers"))
    if(b.contains("uri") && b["uri"].is_string())
      buffers.insert(b["uri"].get<std::string>());
  std::vector<std::optional<std::string>> images;
  for(const Json& i : listOf(gltf, "images"))
    images.push_back(i.contains("uri") && i["uri"].is_string() ? std::optional(i["uri"].get<std::string>()) : std::nullopt);
  if(!listed->contains("include") || !(*listed)["include"].is_object())
    return std::unexpected(std::format("{}: its glTF lists no files", plant.asset));
  for(auto it = (*listed)["include"].begin(); it != (*listed)["include"].end(); ++it) {
    const std::string& rel      = it.key();
    const bool         isBuffer = buffers.contains(rel);
    if(!isBuffer && std::ranges::none_of(images, [&](const auto& uri) { return uri && *uri == rel; }))
      continue;  // only a variant that was left out used it
    const auto file = entryOf(*it, rel);
    if(!file)
      return std::unexpected(file.error());
    if(!fetch::safeRelative(rel))
      return std::unexpected(std::format("{}: a file named {}", plant.asset, rel));
    if(range && isBuffer)
      fetches.push_back({.url = file->first, .to = folder / pathOf(rel), .range = range, .bytes = range->second - range->first});
    else
      fetches.push_back({.url = file->first, .to = folder / pathOf(rel), .bytes = file->second});
  }
  Model model{.plant = &plant};
  for(size_t image = 0; image < images.size(); image++) {
    if(!images[image])
      continue;
    const auto key = fetch::alphaMap(*images[image], plant.asset, kPlantMaps);
    if(!key)
      continue;
    const Json* alpha = mapEntry(*files, *key, kPlantMaps, "png");
    if(!alpha || !fetch::safeRelative(*images[image]))
      continue;
    const auto file = entryOf(*alpha, "alpha map");
    if(!file)
      continue;
    const auto name = nameOf(file->first);
    if(!name)
      return std::unexpected(name.error());
    const std::filesystem::path alphaPath = folder / "textures" / *name;
    fetches.push_back({.url = file->first, .to = alphaPath, .bytes = file->second});
    std::filesystem::path merged = pathOf(*images[image]);
    merged.replace_extension(".rgba.png");
    mask(gltf, image, merged.generic_string());
    model.masks.push_back({folder / pathOf(*images[image]), alphaPath, folder / merged});
  }
  solid(gltf);
  if(plant.leaf)
    leaves(gltf, *plant.leaf);
  const auto name = nameOf(link->first);
  if(!name)
    return std::unexpected(name.error());
  model.file = folder / *name;
  model.gltf = std::move(gltf);
  return model;
}

/// One file fetched: kept where a fetch before left it whole, else written beside it and moved into place
/// once it has as many bytes as its list says
std::expected<void, std::string> fetchFile(KitTransport&                        transport,
                                           const Fetch&                         f,
                                           const std::atomic<bool>&             stop,
                                           const std::function<void(uint64_t)>& onBytes) {
  std::error_code error;
  if(f.bytes > 0 && std::filesystem::file_size(f.to, error) == f.bytes && !error) {
    onBytes(f.bytes);
    return {};
  }
  const std::string name = f.to.filename().string();
  std::filesystem::create_directories(f.to.parent_path(), error);
  std::filesystem::path part = f.to;
  part += ".part";
  std::ofstream out(part, std::ios::binary | std::ios::trunc);
  if(!out)
    return std::unexpected(std::format("{}: can't be written", part.string()));
  uint64_t   written   = 0;
  bool       cancelled = false;
  const auto status    = transport.get(f.url, f.range, [&](std::span<const char> piece) {
    if(stop.load()) {
      cancelled = true;
      return false;
    }
    out.write(piece.data(), std::streamsize(piece.size()));
    written += piece.size();
    onBytes(piece.size());
    return bool(out);
  });
  out.close();
  const auto fail = [&](std::string why) -> std::expected<void, std::string> {
    std::filesystem::remove(part, error);
    return std::unexpected(std::move(why));
  };
  if(cancelled)
    return fail(kCancelled);
  if(!status)
    return fail(std::format("No connection to Poly Haven ({})", status.error()));
  if(f.range && *status != kHttpPartial)
    return fail(std::format("{}: Poly Haven sent the whole file where a part was asked for", name));
  if(*status != kHttpOk && *status != kHttpPartial)
    return fail(std::format("Poly Haven answered {}", *status));
  if(f.bytes > 0 && written != f.bytes)
    return fail(std::format("{}: {} bytes came of {}", name, written, f.bytes));
  std::filesystem::rename(part, f.to, error);
  if(error)
    return fail(std::format("{}: {}", f.to.string(), error.message()));
  return {};
}

std::expected<io::DecodedImage, std::string> decodeFile(const std::filesystem::path& path, bool srgb) {
  const core::MappedFile file = core::MappedFile::open(path);
  if(!file.ok())
    return std::unexpected(file.error());
  io::DecodedImage decoded = io::decodeImage(file.bytes(), srgb);
  if(!decoded.ok())
    return std::unexpected(std::format("{}: {}", path.filename().string(), decoded.error));
  return decoded;
}

/// The colour map and its alpha map as one RGBA PNG (the alpha laid over the colour's size, bilinear)
std::expected<void, std::string> mergeAlpha(const std::filesystem::path& diffuse,
                                            const std::filesystem::path& alpha,
                                            const std::filesystem::path& out) {
  const auto colour = decodeFile(diffuse, false), cover = decodeFile(alpha, false);
  if(!colour)
    return std::unexpected(colour.error());
  if(!cover)
    return std::unexpected(cover.error());
  const scene::Image&  c  = colour->image;
  const scene::Image&  a  = cover->image;
  const auto*          cp = reinterpret_cast<const uint8_t*>(c.levels[0].data());
  const auto*          ap = reinterpret_cast<const uint8_t*>(a.levels[0].data());
  std::vector<uint8_t> merged(size_t(c.width) * c.height * 4);
  for(uint32_t y = 0; y < c.height; y++)
    for(uint32_t x = 0; x < c.width; x++) {
      const size_t at = (size_t(y) * c.width + x) * 4;
      merged[at]      = cp[at];
      merged[at + 1]  = cp[at + 1];
      merged[at + 2]  = cp[at + 2];
      // the alpha map's red, where the colour's pixel is on it
      const float    u  = (float(x) + 0.5f) * float(a.width) / float(c.width) - 0.5f;
      const float    v  = (float(y) + 0.5f) * float(a.height) / float(c.height) - 0.5f;
      const auto     u0 = uint32_t(std::clamp(int(std::floor(u)), 0, int(a.width) - 1)),
                     v0 = uint32_t(std::clamp(int(std::floor(v)), 0, int(a.height) - 1));
      const uint32_t u1 = std::min(u0 + 1, a.width - 1), v1 = std::min(v0 + 1, a.height - 1);
      const float    fu = std::clamp(u - float(u0), 0.0f, 1.0f), fv = std::clamp(v - float(v0), 0.0f, 1.0f);
      const auto     px = [&](uint32_t px, uint32_t py) { return float(ap[(size_t(py) * a.width + px) * 4]); };
      const float value = (px(u0, v0) * (1 - fu) + px(u1, v0) * fu) * (1 - fv) + (px(u0, v1) * (1 - fu) + px(u1, v1) * fu) * fv;
      merged[at + 3] = uint8_t(std::lround(std::clamp(value, 0.0f, 255.0f)));
    }
  const io::EncodedImage png = io::encodePng(c.width, c.height, 4, merged);
  if(!png.ok())
    return std::unexpected(png.error);
  if(const std::string error = io::writeImageFile(out, png.bytes); !error.empty())
    return std::unexpected(error);
  return {};
}

/// What a colour map reflects on average, linear: a planet's ground is its own colour times the map over this
std::expected<std::array<double, 3>, std::string> meanColour(const std::filesystem::path& path) {
  const auto decoded = decodeFile(path, false);
  if(!decoded)
    return std::unexpected(decoded.error());
  const scene::Image&     image = decoded->image;
  std::array<double, 256> linear{};
  for(int v = 0; v < 256; v++) {
    const double c    = double(v) / 255.0;
    linear[size_t(v)] = c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
  }
  std::array<double, 3> sum{};
  const auto*           p      = reinterpret_cast<const uint8_t*>(image.levels[0].data());
  const size_t          pixels = size_t(image.width) * image.height;
  for(size_t i = 0; i < pixels; i++)
    for(size_t c = 0; c < 3; c++)
      sum[c] += linear[p[i * 4 + c]];
  for(double& s : sum)
    s /= double(std::max<size_t>(pixels, 1));
  return sum;
}

/// `src` compressed for the GPU beside it, `<src>.ktx2` (UASTC, Zstandard-packed, with its levels): kept
/// while newer than its source, so an update compresses only what changed
std::expected<std::filesystem::path, std::string> compress(const std::filesystem::path& src, Sampled use) {
  std::filesystem::path out = src;
  out += ".ktx2";
  std::error_code error;
  if(std::filesystem::exists(out, error)
     && std::filesystem::last_write_time(out, error) >= std::filesystem::last_write_time(src, error) && !error)
    return out;
  const bool srgb    = use == Sampled::Colour;
  auto       decoded = decodeFile(src, srgb);
  if(!decoded)
    return std::unexpected(decoded.error());
  const scene::Image& image = decoded->image;
  nv_ktx::Image       ktx;
  if(const auto failed = ktx.allocate(uint32_t(image.levels.size()), 0, 1))  // (0 layers: not an array)
    return std::unexpected(*failed);
  ktx.mip0Width  = image.width;
  ktx.mip0Height = image.height;
  ktx.mip0Depth  = 1;
  ktx.format     = srgb ? VK_FORMAT_B8G8R8A8_SRGB : VK_FORMAT_B8G8R8A8_UNORM;
  for(uint32_t level = 0; level < image.levels.size(); level++) {
    std::vector<char>& bytes = ktx.subresource(level);
    bytes.resize(image.levels[level].size());
    const auto* p = reinterpret_cast<const uint8_t*>(image.levels[level].data());
    for(size_t i = 0; i + 3 < bytes.size(); i += 4) {  // RGBA to BGRA, as the encoder takes it
      bytes[i]     = char(p[i + 2]);
      bytes[i + 1] = char(p[i + 1]);
      bytes[i + 2] = char(p[i]);
      bytes[i + 3] = char(p[i + 3]);
    }
  }
  nv_ktx::WriteSettings settings;
  settings.encodeRgba8ToFormat = nv_ktx::EncodeRgba8ToFormat::UASTC;  // (Basis Universal's own packing, Zstandard)
  std::filesystem::path part   = out;
  part += ".part";
  {
    std::ofstream stream(part, std::ios::binary | std::ios::trunc);
    if(!stream)
      return std::unexpected(std::format("{}: can't be written", part.string()));
    if(const auto failed = ktx.writeKTX2Stream(stream, settings))
      return std::unexpected(std::format("{}: {}", src.filename().string(), *failed));
  }
  std::filesystem::rename(part, out, error);
  if(error)
    return std::unexpected(std::format("{}: {}", out.string(), error.message()));
  return out;
}

bool hasMature(const std::filesystem::path& dir) {
  return kitStatus(dir).mature;
}

}  // namespace

namespace fetch {

bool safeRelative(const std::string& rel) {
  if(rel.empty())
    return false;
  size_t from = 0;
  while(from <= rel.size()) {
    const size_t      to   = rel.find('/', from);
    const std::string part = rel.substr(from, to == std::string::npos ? std::string::npos : to - from);
    if(part.empty() || part == "." || part == ".." || part.find_first_of("\\:") != std::string::npos)
      return false;
    if(to == std::string::npos)
      break;
    from = to + 1;
  }
  return true;
}

std::optional<std::string> alphaMap(const std::string& uri, const std::string& asset, const std::string& maps) {
  const std::string name = uri.substr(uri.find_last_of('/') == std::string::npos ? 0 : uri.find_last_of('/') + 1);
  const size_t      dot  = name.find_last_of('.');
  if(dot == std::string::npos)
    return std::nullopt;
  std::string stem = name.substr(0, dot);
  if(!stem.starts_with(asset + "_"))
    return std::nullopt;
  stem = stem.substr(asset.size() + 1);
  if(!stem.ends_with("_" + maps))
    return std::nullopt;
  stem = stem.substr(0, stem.size() - maps.size() - 1);
  if(!stem.ends_with("diff"))
    return std::nullopt;
  return stem.substr(0, stem.size() - 4) + "alpha";
}

std::optional<std::pair<uint64_t, uint64_t>> trim(std::string& text, uint64_t heaviest, uint64_t lightest) {
  Json gltf = Json::parse(text, nullptr, false);
  if(gltf.is_discarded() || (heaviest == 0 && lightest == 0) || listOf(gltf, "buffers").size() != 1
     || !listOf(gltf, "skins").empty() || !listOf(gltf, "animations").empty())
    return std::nullopt;
  for(const Json& e : listOf(gltf, "extensionsUsed"))
    if(e.is_string()
       && (e.get<std::string>().find("draco") != std::string::npos || e.get<std::string>().find("meshopt") != std::string::npos))
      return std::nullopt;
  for(const Json& a : listOf(gltf, "accessors"))
    if(a.contains("sparse"))
      return std::nullopt;
  for(const Json& i : listOf(gltf, "images"))
    if(i.contains("bufferView"))
      return std::nullopt;
  std::vector<uint64_t> weights;
  for(const Json& m : listOf(gltf, "meshes"))
    weights.push_back(trianglesOf(gltf, m));
  if(weights.empty())
    return std::nullopt;
  const size_t     least = size_t(std::ranges::min_element(weights) - weights.begin());
  const uint64_t   cap   = heaviest == 0 ? UINT64_MAX : heaviest;
  std::set<size_t> meshes;
  for(size_t i = 0; i < weights.size(); i++)
    if(weights[i] <= cap && weights[i] >= lightest)
      meshes.insert(i);
  if(meshes.empty())
    meshes.insert(least);
  if(meshes.size() == weights.size())
    return std::nullopt;

  // what the kept meshes use
  std::set<size_t> nodes, accessors, materials, views, textures, images;
  const Json&      nodeList = listOf(gltf, "nodes");
  for(size_t i = 0; i < nodeList.size(); i++)
    if(!nodeList[i].contains("mesh") || meshes.contains(nodeList[i]["mesh"].get<size_t>()))
      nodes.insert(i);
  for(const size_t m : meshes)
    for(const Json& p : listOf(gltf["meshes"][m], "primitives")) {
      if(p.contains("indices"))
        accessors.insert(p["indices"].get<size_t>());
      if(p.contains("material"))
        materials.insert(p["material"].get<size_t>());
      if(p.contains("attributes"))
        for(const Json& a : p["attributes"])
          if(const auto i = indexOf(a))
            accessors.insert(*i);
      for(const Json& target : listOf(p, "targets"))
        for(const Json& a : target)
          if(const auto i = indexOf(a))
            accessors.insert(*i);
    }
  for(const size_t a : accessors)
    if(gltf["accessors"][a].contains("bufferView"))
      views.insert(gltf["accessors"][a]["bufferView"].get<size_t>());
  for(const size_t m : materials)
    eachIndex(gltf["materials"][m], "index", [&](Json& v) { textures.insert(v.get<size_t>()); });
  for(const size_t t : textures)
    if(t < listOf(gltf, "textures").size())
      eachIndex(gltf["textures"][t], "source", [&](Json& v) { images.insert(v.get<size_t>()); });
  if(views.empty())
    return std::nullopt;
  uint64_t from = UINT64_MAX, to = 0;
  for(const size_t v : views) {
    const Json&    view  = gltf["bufferViews"][v];
    const uint64_t start = view.value("byteOffset", uint64_t(0));
    from                 = std::min(from, start);
    to                   = std::max(to, start + view.value("byteLength", uint64_t(0)));
  }

  // the lists without the rest, and every index into them moved
  const auto nodeMap = compact(gltf, "nodes", nodes), meshMap = compact(gltf, "meshes", meshes);
  const auto accessorMap = compact(gltf, "accessors", accessors), viewMap = compact(gltf, "bufferViews", views);
  const auto materialMap = compact(gltf, "materials", materials), textureMap = compact(gltf, "textures", textures);
  const auto imageMap  = compact(gltf, "images", images);
  const auto keptNodes = [&](Json& list) {
    Json kept = Json::array();
    for(const Json& n : list)
      if(const auto i = indexOf(n); i && *i < nodeMap.size() && nodeMap[*i])
        kept.push_back(*nodeMap[*i]);
    list = std::move(kept);
  };
  if(gltf.contains("scenes"))
    for(Json& scene : gltf["scenes"])
      if(scene.contains("nodes"))
        keptNodes(scene["nodes"]);
  if(gltf.contains("nodes"))
    for(Json& node : gltf["nodes"]) {
      if(node.contains("mesh"))
        remap(node["mesh"], meshMap);
      if(node.contains("children"))
        keptNodes(node["children"]);
    }
  if(gltf.contains("meshes"))
    for(Json& mesh : gltf["meshes"])
      if(mesh.contains("primitives"))
        for(Json& p : mesh["primitives"]) {
          if(p.contains("indices"))
            remap(p["indices"], accessorMap);
          if(p.contains("material"))
            remap(p["material"], materialMap);
          if(p.contains("attributes"))
            for(Json& a : p["attributes"])
              remap(a, accessorMap);
          if(p.contains("targets"))
            for(Json& target : p["targets"])
              for(Json& a : target)
                remap(a, accessorMap);
        }
  if(gltf.contains("accessors"))
    for(Json& accessor : gltf["accessors"])
      if(accessor.contains("bufferView"))
        remap(accessor["bufferView"], viewMap);
  if(gltf.contains("bufferViews"))
    for(Json& view : gltf["bufferViews"])
      view["byteOffset"] = view.value("byteOffset", uint64_t(0)) - from;
  if(gltf.contains("materials"))
    for(Json& material : gltf["materials"])
      eachIndex(material, "index", [&](Json& v) { remap(v, textureMap); });
  if(gltf.contains("textures"))
    for(Json& texture : gltf["textures"])
      eachIndex(texture, "source", [&](Json& v) { remap(v, imageMap); });
  gltf["buffers"][0]["byteLength"] = to - from;
  text                             = gltf.dump();
  return std::pair(from, to);
}

}  // namespace fetch

std::string progressText(const FetchProgress& p) {
  const auto mb = [](uint64_t bytes) { return uint64_t(std::llround(double(bytes) / double(1 << 20))); };
  if(p.total == 0)
    return p.step.empty() ? std::string("Starting") : p.step;
  if(p.done >= p.total)
    return p.step.empty() ? std::string("Finishing") : p.step;
  return std::format("{} of {} MB", mb(p.done), mb(p.total));
}

std::expected<KitStatus, std::string> fetchKit(const std::filesystem::path&              dir,
                                               bool                                      mature,
                                               KitTransport&                             transport,
                                               const std::atomic<bool>&                  stop,
                                               const std::function<void(FetchProgress)>& progress) {
  mature = mature || hasMature(dir);
  std::error_code error;
  std::filesystem::create_directories(dir, error);
  if(error)
    return std::unexpected(std::format("{}: {}", dir.string(), error.message()));
  // a kit of another recipe is not whole until this one is written; it stays listed as it was meanwhile,
  // so a fetch that stops leaves a kit that still plants and still says it is stale
  progress({.step = "Asking Poly Haven"});
  std::vector<Fetch> fetches;
  std::vector<Model> models;
  for(const Plant& plant : kPlants) {
    if(plant.mature && !mature)
      continue;
    if(stop.load())
      return std::unexpected(kCancelled);
    auto model = planPlant(transport, dir, plant, fetches);
    if(!model)
      return std::unexpected(model.error());
    models.push_back(std::move(*model));
  }
  Json       grounds    = Json::object();
  const auto groundMaps = [&](const char* asset, double tile) -> std::expected<Json, std::string> {
    const auto files = readJson(transport, std::string(kPolyHavenApi) + asset);
    if(!files)
      return std::unexpected(files.error());
    Json maps = Json::object();
    for(const auto& [key, name] : kGroundMapNames) {
      const Json* listed = mapEntry(*files, key, kGroundMaps, "jpg");
      if(!listed)
        return std::unexpected(std::format("{}: no {} map", asset, name));
      const auto file = entryOf(*listed, name);
      if(!file)
        return std::unexpected(file.error());
      const auto fileName = nameOf(file->first);
      if(!fileName)
        return std::unexpected(fileName.error());
      const std::filesystem::path to = dir / asset / *fileName;
      maps[name]                     = relOf(dir, to);
      fetches.push_back({.url = file->first, .to = to, .bytes = file->second});
    }
    maps["tile"] = tile;
    return maps;
  };
  for(const Layer& layer : kLayers) {
    if(stop.load())
      return std::unexpected(kCancelled);
    auto maps = groundMaps(layer.asset, layer.tile);
    if(!maps)
      return std::unexpected(maps.error());
    grounds[layer.kind] = std::move(*maps);
  }
  for(const Ground& ground : kGrounds) {
    auto maps = groundMaps(ground.asset, ground.tile);
    if(!maps)
      return std::unexpected(maps.error());
    (*maps)["tint"]      = ground.tint;
    (*maps)["tintDry"]   = ground.tintDry;
    (*maps)["tintWoods"] = ground.tintWoods;
    (*maps)["albedo"]    = ground.albedo;
    grounds[ground.kind] = std::move(*maps);
  }

  uint64_t total = 0, done = 0;
  for(const Fetch& f : fetches)
    total += f.bytes;
  auto told = Clock::now();
  for(const Fetch& f : fetches) {
    const std::string step = f.to.filename().string();
    const auto        got  = fetchFile(transport, f, stop, [&](uint64_t bytes) {
      done += bytes;
      if(Clock::now() - told >= kProgressEvery) {
        told = Clock::now();
        progress({.done = done, .total = total, .step = step});
      }
    });
    if(!got)
      return std::unexpected(got.error());
  }

  progress({.done = total, .total = total, .step = "Preparing the plants"});
  for(const Model& model : models)
    for(const auto& [diffuse, alpha, merged] : model.masks)
      if(const auto merging = mergeAlpha(diffuse, alpha, merged); !merging)
        return std::unexpected(merging.error());
  // every image compressed, and named by the compressed file: the plants' by their glTFs, the grounds' by
  // the kit
  std::vector<std::pair<std::filesystem::path, Sampled>> cooks;
  for(const Model& model : models) {
    const auto  uses   = imageUses(model.gltf);
    const Json& images = listOf(model.gltf, "images");
    for(size_t i = 0; i < images.size(); i++)
      if(images[i].contains("uri") && uses[i]) {
        const std::string uri = images[i]["uri"].get<std::string>();
        if(!fetch::safeRelative(uri))
          return std::unexpected(std::format("an image named {}", uri));
        cooks.emplace_back(model.file.parent_path() / pathOf(uri), *uses[i]);
      }
  }
  for(auto& [kind, maps] : grounds.items()) {
    for(const auto& [key, use] : std::array<std::pair<const char*, Sampled>, 3>{
            {{"diffuse", Sampled::Colour}, {"normal", Sampled::Normal}, {"arm", Sampled::Data}}})
      if(maps.contains(key))
        cooks.emplace_back(dir / pathOf(maps[key].get<std::string>()), use);
    if(maps.contains("diffuse")) {
      const auto mean = meanColour(dir / pathOf(maps["diffuse"].get<std::string>()));
      if(!mean)
        return std::unexpected(mean.error());
      maps["mean"] = *mean;
    }
  }
  for(size_t n = 0; n < cooks.size(); n++) {
    if(stop.load())
      return std::unexpected(kCancelled);
    progress({.step = std::format("Compressing the textures ({} of {})", n + 1, cooks.size())});
    if(const auto cooked = compress(cooks[n].first, cooks[n].second); !cooked)
      return std::unexpected(cooked.error());
  }
  for(Model& model : models) {
    const auto uses = imageUses(model.gltf);
    if(model.gltf.contains("images"))
      for(size_t i = 0; i < model.gltf["images"].size(); i++) {
        Json& image = model.gltf["images"][i];
        if(image.contains("uri") && i < uses.size() && uses[i]) {
          image["uri"]      = image["uri"].get<std::string>() + ".ktx2";
          image["mimeType"] = "image/ktx2";
        }
      }
  }
  for(auto& [kind, maps] : grounds.items())
    for(const char* key : {"diffuse", "normal", "arm"})
      if(maps.contains(key))
        maps[key] = maps[key].get<std::string>() + ".ktx2";
  Json plants = Json::array();
  for(const Model& model : models) {
    std::ofstream out(model.file, std::ios::binary | std::ios::trunc);
    if(!(out << model.gltf.dump()))
      return std::unexpected(std::format("{}: can't be written", model.file.string()));
    plants.push_back({{"role", model.plant->role}, {"file", relOf(dir, model.file)}});
  }
  const Json    kit = {{"version", kKitVersion},
                       {"recipe", kKitRecipe},
                       {"source", "Poly Haven (polyhaven.com), CC0"},
                       {"plants", plants},
                       {"ground", grounds}};
  std::ofstream out(dir / kKitFile, std::ios::binary | std::ios::trunc);
  if(!(out << kit.dump(2)))
    return std::unexpected(std::format("{}: can't be written", kKitFile));
  out.close();
  return kitStatus(dir);
}

}  // namespace fv::plants
