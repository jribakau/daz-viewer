#include "engine/doc/materials.hpp"

#include "engine/doc/document.hpp"

#include <algorithm>

namespace fv::doc {

std::shared_ptr<const PropMaterials> madeMaterials(const scene::Model&                                       model,
                                                   scene::MaterialChoices                                    choices,
                                                   std::shared_ptr<const scene::MaterialSet>                 made,
                                                   std::vector<scene::MaterialEdits>                         edits,
                                                   std::vector<std::pair<std::string, scene::MaterialEdits>> kept) {
  const bool edited = std::ranges::any_of(edits, [](const scene::MaterialEdits& e) { return !e.empty(); });
  if(!edited)
    edits.clear();
  if(choices.empty() && !made && !edited && kept.empty())
    return nullptr;
  auto out     = std::make_shared<PropMaterials>();
  out->choices = std::move(choices);
  out->made    = std::move(made);
  out->edits   = std::move(edits);
  out->kept    = std::move(kept);
  if(!edited)
    out->drawn = out->made;
  else {
    auto drawn = std::make_shared<scene::MaterialSet>();
    if(out->made)
      *drawn = *out->made;
    else
      *drawn = {.materials = model.materials, .images = model.images, .surfaces = model.surfaces};
    for(size_t m = 0; m < drawn->materials.size() && m < out->edits.size(); ++m)
      scene::applyEdits(drawn->materials[m], out->edits[m]);
    out->drawn = std::move(drawn);
  }
  return out;
}

const scene::MaterialSet* drawnMaterials(const Prop& prop) {
  return prop.materials && prop.model ? prop.materials->drawn.get() : nullptr;
}

std::span<const scene::Material> materialsOf(const Prop& prop) {
  if(const scene::MaterialSet* drawn = drawnMaterials(prop))
    return drawn->materials;
  return prop.model ? std::span<const scene::Material>(prop.model->materials) : std::span<const scene::Material>();
}

std::span<const scene::SurfaceFacts> surfacesOf(const Prop& prop) {
  if(prop.materials && prop.materials->made && prop.model)
    return prop.materials->made->surfaces;
  return prop.model ? std::span<const scene::SurfaceFacts>(prop.model->surfaces) : std::span<const scene::SurfaceFacts>();
}

std::span<const std::shared_ptr<const scene::Image>> imagesOf(const Prop& prop) {
  if(const scene::MaterialSet* drawn = drawnMaterials(prop))
    return drawn->images;
  return prop.model ? std::span<const std::shared_ptr<const scene::Image>>(prop.model->images) :
                      std::span<const std::shared_ptr<const scene::Image>>();
}

const scene::MaterialEdits& editsOf(const Prop& prop, uint32_t material) {
  static const scene::MaterialEdits kNone;
  if(!prop.materials || material >= prop.materials->edits.size())
    return kNone;
  return prop.materials->edits[material];
}

}  // namespace fv::doc
