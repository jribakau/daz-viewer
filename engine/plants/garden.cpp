// The kit's plants as the scene draws them (garden.hpp).

#include "engine/plants/garden.hpp"

#include <algorithm>

namespace fv::plants {

const std::vector<Garden::Variant>* Garden::variantsOf(const std::string& role, const std::string& drawnAs) const {
  if(const auto found = roles.find(role); found != roles.end() && !found->second.empty())
    return &found->second;
  if(!drawnAs.empty())
    if(const auto found = roles.find(drawnAs); found != roles.end() && !found->second.empty())
      return &found->second;
  return nullptr;
}

uint64_t Garden::meshBytes() const {
  uint64_t total = 0;
  for(const auto& set : sets)
    total += set->positions.size() * sizeof(glm::vec3) + set->normals.size() * sizeof(glm::vec3)
             + set->texCoords.size() * sizeof(glm::vec2) + set->tangents.size() * sizeof(glm::vec4)
             + set->colors.size() * sizeof(uint32_t);
  for(const scene::Part& part : parts)
    total += part.indices.size() * sizeof(uint32_t);
  return total;
}

uint64_t Garden::imageBytes() const {
  uint64_t total = 0;
  for(const auto& image : images)
    for(const auto& level : image->levels)
      total += level.size();
  return total;
}

Garden gardenOf(std::span<const std::shared_ptr<const PlantModel>> models) {
  Garden out;
  for(const auto& model : models) {
    if(!model)
      continue;
    const auto materials = uint32_t(out.materials.size()), images = uint32_t(out.images.size());
    const auto sets = uint32_t(out.sets.size()), parts = uint32_t(out.parts.size());
    for(scene::Material m : model->materials) {
      for(scene::TextureRef* texture : m.textures())
        if(texture->image)
          *texture->image += images;
      out.materials.push_back(std::move(m));
    }
    out.images.insert(out.images.end(), model->images.begin(), model->images.end());
    out.sets.insert(out.sets.end(), model->sets.begin(), model->sets.end());
    for(scene::Part part : model->parts) {
      part.vertices += sets;
      part.material += materials;
      out.parts.push_back(std::move(part));
    }
    std::vector<Garden::Variant>& of = out.roles[model->role];
    for(const PlantModel::Variant& v : model->variants) {
      Garden::Variant variant{.base = v.base, .halfWidth = v.halfWidth, .height = v.height};
      for(const uint32_t p : v.parts)
        variant.parts.push_back(p + parts);
      of.push_back(std::move(variant));
    }
  }
  return out;
}

size_t addTile(Garden& garden, const Cover& cover, int seed) {
  Garden::Tile tile{.cover = cover};
  const auto   found = garden.roles.find(cover.role);
  if(found == garden.roles.end() || found->second.empty()) {
    garden.tiles.push_back(std::move(tile));
    return garden.tiles.size() - 1;
  }
  const std::vector<Garden::Variant>&       variants = found->second;
  const std::vector<std::vector<glm::mat4>> placed   = patch(seed, cover, uint32_t(variants.size()));
  // what every variant's sets have, the merged one has
  bool colours = false, tangents = true, uvs = true;
  for(const Garden::Variant& v : variants)
    for(const uint32_t p : v.parts) {
      const scene::Vertices& set = *garden.sets[garden.parts[p].vertices];
      colours                    = colours || set.colors.size() == set.positions.size();
      tangents                   = tangents && set.tangents.size() == set.positions.size();
      uvs                        = uvs && set.texCoords.size() == set.positions.size();
    }
  scene::Vertices                    merged;
  std::vector<uint32_t>              materials;  // a run of the merged mesh each
  std::vector<std::vector<uint32_t>> runs;
  for(size_t v = 0; v < variants.size(); v++) {
    for(const glm::mat4& place : placed[v]) {
      const glm::mat4 to   = place * variants[v].base;
      const glm::mat3 turn = glm::mat3(glm::transpose(glm::inverse(glm::mat3(to))));
      // each set of the variant once, its parts' triangles over it
      std::map<uint32_t, uint32_t> firstOf;
      for(const uint32_t p : variants[v].parts) {
        const scene::Part&     part = garden.parts[p];
        const scene::Vertices& set  = *garden.sets[part.vertices];
        if(set.positions.empty())
          continue;
        auto [at, added] = firstOf.try_emplace(part.vertices, uint32_t(merged.positions.size()));
        if(added) {
          const bool normals = set.normals.size() == set.positions.size();
          for(size_t i = 0; i < set.positions.size(); i++) {
            merged.positions.push_back(glm::vec3(to * glm::vec4(set.positions[i], 1.0f)));
            merged.normals.push_back(normals ? glm::normalize(turn * set.normals[i]) : glm::vec3(0.0f, 1.0f, 0.0f));
            if(tangents)
              merged.tangents.emplace_back(glm::normalize(glm::mat3(to) * glm::vec3(set.tangents[i])), set.tangents[i].w);
            if(uvs)
              merged.texCoords.push_back(set.texCoords[i]);
            if(colours)
              merged.colors.push_back(set.colors.size() == set.positions.size() ? set.colors[i] :
                                                                                  scene::packColor(glm::vec4(1.0f)));
          }
        }
        size_t slot = size_t(std::ranges::find(materials, part.material) - materials.begin());
        if(slot == materials.size()) {
          materials.push_back(part.material);
          runs.emplace_back();
        }
        for(const uint32_t i : part.indices)
          runs[slot].push_back(at->second + i);
      }
    }
    tile.plants += placed[v].size();
  }
  if(merged.positions.empty()) {
    garden.tiles.push_back(std::move(tile));
    return garden.tiles.size() - 1;
  }
  // a tinted cover draws with copies of its plants' materials, tinted
  if(cover.tint != glm::vec3(1.0F))
    for(uint32_t& material : materials) {
      scene::Material copy = garden.materials[material];
      copy.baseColor       = glm::vec4(glm::vec3(copy.baseColor) * cover.tint, copy.baseColor.w);
      // (what a leaf passes on is tinted too where the materials have it: port/lobes' diffuseTransmission)
      copy.name += " (tinted)";
      material = uint32_t(garden.materials.size());
      garden.materials.push_back(std::move(copy));
    }
  const auto set = uint32_t(garden.sets.size());
  garden.sets.push_back(std::make_shared<const scene::Vertices>(std::move(merged)));
  for(size_t slot = 0; slot < runs.size(); slot++) {
    tile.parts.push_back(uint32_t(garden.parts.size()));
    garden.parts.push_back({.vertices = set, .indices = std::move(runs[slot]), .material = materials[slot]});
  }
  garden.tiles.push_back(std::move(tile));
  return garden.tiles.size() - 1;
}

}  // namespace fv::plants
