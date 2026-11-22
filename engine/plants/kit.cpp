// The backdrop's kit (kit.hpp): its list read, and its plants' models and ground maps for the scene.

#include "engine/plants/kit.hpp"

#include "engine/core/mapped_file.hpp"
#include "engine/io/gltf_import.hpp"
#include "engine/io/image_decode.hpp"
#include "engine/scene/model.hpp"

#include <json.hpp>  // nlohmann's, from nvpro_core2's third_party

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <limits>
#include <set>

namespace fv::plants {

namespace {

using Json = nlohmann::json;

// The least a ground's maps' repeat is, metres
constexpr float kLeastTile = 0.1F;

std::expected<Json, KitError> readJson(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if(!in)
    return std::unexpected(KitError{.missing = true, .what = std::format("no {}", path.filename().string())});
  Json j = Json::parse(in, nullptr, false);
  if(j.is_discarded())
    return std::unexpected(KitError{.what = std::format("{} is not JSON", path.filename().string())});
  return j;
}

// A path out of a kit's list, as one under its folder: no way up or out of it
std::optional<std::filesystem::path> under(const std::filesystem::path& dir, const std::string& rel) {
  std::filesystem::path out  = dir;
  size_t                from = 0;
  while(from <= rel.size()) {
    const size_t      to   = rel.find('/', from);
    const std::string part = rel.substr(from, to == std::string::npos ? std::string::npos : to - from);
    if(part.empty() || part == "." || part == ".." || part.find_first_of("\\:") != std::string::npos)
      return std::nullopt;
    out /= std::filesystem::path(std::u8string(part.begin(), part.end()));
    if(to == std::string::npos)
      break;
    from = to + 1;
  }
  return out;
}

std::expected<std::vector<KitPlant>, KitError> plantsOf(const Json& j, const std::filesystem::path& dir, const char* name) {
  if(!j.is_object() || !j.contains("plants") || !j["plants"].is_array())
    return std::unexpected(KitError{.what = std::format("{} lists no plants", name)});
  std::vector<KitPlant> out;
  for(const Json& p : j["plants"]) {
    if(!p.is_object() || !p.contains("role") || !p["role"].is_string() || !p.contains("file") || !p["file"].is_string())
      return std::unexpected(KitError{.what = std::format("{}: a plant needs a role and a file", name)});
    const auto file = under(dir, p["file"].get<std::string>());
    if(!file)
      return std::unexpected(
          KitError{.what = std::format("{}: a plant's file {} is outside the kit", name, p["file"].get<std::string>())});
    const uint64_t heaviest = p.contains("heaviest") && p["heaviest"].is_number_unsigned() ? p["heaviest"].get<uint64_t>() : 0;
    out.push_back({.role = p["role"].get<std::string>(), .file = *file, .heaviest = heaviest});
  }
  return out;
}

bool rgbOf(const Json& g, const char* key, glm::vec3& out) {
  if(!g.contains(key) || !g[key].is_array() || g[key].size() != 3 || !g[key][0].is_number() || !g[key][1].is_number()
     || !g[key][2].is_number())
    return false;
  out = {g[key][0].get<float>(), g[key][1].get<float>(), g[key][2].get<float>()};
  return true;
}

}  // namespace

std::vector<const KitPlant*> KitList::of(const std::string& role) const {
  std::vector<const KitPlant*> out;
  for(const KitPlant& p : plants)
    if(p.role == role)
      out.push_back(&p);
  return out;
}

std::expected<KitList, KitError> readKitList(const std::filesystem::path& dir) {
  const auto j = readJson(dir / kKitFile);
  if(!j)
    return std::unexpected(j.error());
  KitList kit;
  kit.dir     = dir;
  kit.recipe  = j->contains("recipe") && (*j)["recipe"].is_number_unsigned() ? (*j)["recipe"].get<uint64_t>() : 0;
  auto listed = plantsOf(*j, dir, kKitFile);
  if(!listed)
    return std::unexpected(listed.error());
  kit.plants = std::move(*listed);
  // and the user's own beside them; one that can't be read is said, as the kit's is
  if(const auto local = readJson(dir / kKitLocalFile); local) {
    auto own = plantsOf(*local, dir, kKitLocalFile);
    if(!own)
      return std::unexpected(own.error());
    kit.plants.insert(kit.plants.end(), own->begin(), own->end());
  } else if(!local.error().missing)
    return std::unexpected(local.error());
  if(j->contains("ground") && (*j)["ground"].is_object())
    for(auto it = (*j)["ground"].begin(); it != (*j)["ground"].end(); ++it) {
      const Json& g = it.value();
      if(!g.is_object())
        continue;
      KitGround  ground;
      const auto map = [&](const char* key, std::filesystem::path& out) {
        if(g.contains(key) && g[key].is_string())
          if(const auto path = under(dir, g[key].get<std::string>()))
            out = *path;
      };
      map("diffuse", ground.diffuse);
      map("normal", ground.normal);
      map("arm", ground.arm);
      if(g.contains("tile") && g["tile"].is_number())
        ground.tile = std::max(g["tile"].get<float>(), kLeastTile);
      rgbOf(g, "color", ground.color);
      rgbOf(g, "tint", ground.tint);
      if(!rgbOf(g, "tintDry", ground.tintDry))
        ground.tintDry = ground.tint;
      rgbOf(g, "tintWoods", ground.tintWoods);
      rgbOf(g, "albedo", ground.albedo);
      rgbOf(g, "mean", ground.mean);
      kit.ground[it.key()] = ground;
    }
  return kit;
}

KitStatus kitStatus(const std::filesystem::path& dir) {
  KitStatus  status;
  const auto j = readJson(dir / kKitFile);
  if(!j || !j->is_object())
    return status;
  const uint64_t recipe = j->contains("recipe") && (*j)["recipe"].is_number_unsigned() ? (*j)["recipe"].get<uint64_t>() : 0;
  status.ready = recipe == kKitRecipe;
  status.stale = recipe != kKitRecipe && j->contains("recipe");
  if(j->contains("plants") && (*j)["plants"].is_array())
    for(const Json& p : (*j)["plants"])
      if(p.is_object() && p.contains("role") && p["role"] == kGrownRole)
        status.mature = true;
  return status;
}

uint64_t PlantModel::bytes() const {
  uint64_t total = 0;
  for(const auto& set : sets)
    total += set->positions.size() * sizeof(glm::vec3) + set->normals.size() * sizeof(glm::vec3)
             + set->texCoords.size() * sizeof(glm::vec2) + set->tangents.size() * sizeof(glm::vec4)
             + set->colors.size() * sizeof(uint32_t);
  for(const scene::Part& part : parts)
    total += part.indices.size() * sizeof(uint32_t);
  for(const auto& image : images)
    for(const auto& level : image->levels)
      total += level.size();
  return total;
}

std::expected<PlantModel, std::string> readPlant(const KitPlant& plant, std::stop_token stop) {
  io::ImportResult imported = io::importGltf(plant.file, stop);
  if(!imported.ok())
    return std::unexpected(std::format("{}: {}", plant.file.filename().string(), imported.error));
  scene::Model& model = imported.model;
  // a variant too heavy for a backdrop draws nothing: its node's placements go
  if(plant.heaviest > 0) {
    std::map<uint32_t, uint64_t> triangles;
    for(const scene::NodePlacement& placed : model.placements)
      if(placed.part < model.parts.size())
        triangles[placed.node] += model.parts[placed.part].triangleCount();
    std::erase_if(model.placements,
                  [&](const scene::NodePlacement& placed) { return triangles[placed.node] > plant.heaviest; });
  }
  if(const std::string problem = model.firstProblem(); !problem.empty())
    return std::unexpected(std::format("{}: {}", plant.file.filename().string(), problem));
  scene::RenderScene flat;
  scene::flatten(model, {}, glm::mat4(1.0f), flat);
  PlantModel out;
  out.role      = plant.role;
  out.file      = plant.file;
  out.materials = std::move(flat.materials);
  out.images    = std::move(flat.images);
  for(size_t s = 0; s < flat.vertices.size(); s++)
    out.sets.push_back(flat.vertices.item(s));
  out.parts = std::move(flat.parts);
  // every node that draws is a variant: its own turn and scale kept for its copies, and its place in its
  // file (a row for show) dropped
  std::map<uint32_t, size_t> variantOf;
  for(const scene::Placement& placed : flat.placements) {
    auto [at, added] = variantOf.try_emplace(placed.node, out.variants.size());
    if(added) {
      PlantModel::Variant v;
      v.base    = placed.toWorld;
      v.base[3] = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
      out.variants.push_back(v);
    }
    PlantModel::Variant& v = out.variants[at->second];
    v.parts.push_back(placed.part);
    v.triangles += out.parts[placed.part].triangleCount();
  }
  // how far each reaches from its foot on the plan, and how high: its sets' boxes, as its node turns and
  // sizes them
  for(PlantModel::Variant& v : out.variants)
    for(const uint32_t p : v.parts) {
      const scene::Vertices& set = *out.sets[out.parts[p].vertices];
      if(set.positions.empty())
        continue;
      glm::vec3 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
      for(const glm::vec3& position : set.positions) {
        lo = glm::min(lo, position);
        hi = glm::max(hi, position);
      }
      for(int c = 0; c < 8; c++) {
        const glm::vec3 q = glm::vec3(v.base * glm::vec4(c & 1 ? hi.x : lo.x, c & 2 ? hi.y : lo.y, c & 4 ? hi.z : lo.z, 1.0f));
        v.halfWidth = std::max({v.halfWidth, std::abs(q.x), std::abs(q.z)});
        v.height    = std::max(v.height, q.y);
      }
    }
  return out;
}

std::vector<std::shared_ptr<const scene::Image>> GroundMaps::images() const {
  std::vector<std::shared_ptr<const scene::Image>> out;
  for(const auto& image : {diffuse, normal, arm})
    if(image)
      out.push_back(image);
  return out;
}

GroundMaps readGround(const KitGround& ground, const std::string& kind, std::vector<std::string>& notes) {
  GroundMaps out;
  const auto read = [&](const std::filesystem::path& path, bool srgb) -> std::shared_ptr<const scene::Image> {
    if(path.empty())
      return nullptr;
    const core::MappedFile file = core::MappedFile::open(path);
    if(!file.ok()) {
      notes.push_back(std::format("the {} ground's {} can't be read", kind, path.filename().string()));
      return nullptr;
    }
    io::DecodedImage decoded = io::decodeImage(file.bytes(), srgb);
    if(!decoded.ok()) {
      notes.push_back(std::format("the {} ground's {}: {}", kind, path.filename().string(), decoded.error));
      return nullptr;
    }
    decoded.image.source = path.filename().string();
    return std::make_shared<const scene::Image>(std::move(decoded.image));
  };
  out.diffuse        = read(ground.diffuse, true);
  out.normal         = read(ground.normal, false);
  out.arm            = read(ground.arm, false);
  scene::Material& m = out.material;
  m.name             = std::format("Backdrop {} ground", kind);
  m.metallic         = 0.0f;
  m.roughness        = 1.0f;
  uint32_t next      = 0;
  if(out.diffuse)
    m.baseColorTexture.image = next++;
  else if(ground.color.x >= 0.0f)
    m.baseColor = glm::vec4(ground.color, 1.0f);
  if(out.normal)
    m.normalTexture.image = next++;
  if(out.arm) {
    // occlusion, roughness and metal in one image, as glTF packs them
    m.metallicRoughnessTexture.image = next++;
    m.metallic                       = 1.0f;
  }
  return out;
}

}  // namespace fv::plants
