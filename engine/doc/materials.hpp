#pragma once

#include "engine/scene/material_edits.hpp"
#include "engine/scene/model.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace fv::doc {

struct Prop;

/// What the user made of a prop's materials over its model's own (the Material tab's): the DAZ presets
/// chosen for it and the materials they made, each material's edits, and the materials it is drawn with.
/// Never changed once made, as the version that holds it: an edit makes a new one, sharing the images.
struct PropMaterials {
  scene::MaterialChoices choices;  ///< a DAZ figure's presets, as its scene file keeps them
  /// The materials its choices and its swapped maps made of its DAZ surfaces, in place of its model's;
  /// none: its model's own, as it was read (with the choices it was read with)
  std::shared_ptr<const scene::MaterialSet> made;
  /// One a material of its model, each what the user changed of it; none when none is edited
  std::vector<scene::MaterialEdits> edits;
  /// `made` (or its model's own) with the edits laid over (scene::applyEdits): what it is drawn with
  std::shared_ptr<const scene::MaterialSet> drawn;
};

/// A prop's materials with these choices, `made` and `edits` (one a material of `model`, or none):
/// `drawn` laid over them. The images and the materials' own are shared, not copied: only the materials
/// are, one by one.
std::shared_ptr<const PropMaterials> madeMaterials(const scene::Model&                       model,
                                                   scene::MaterialChoices                    choices,
                                                   std::shared_ptr<const scene::MaterialSet> made,
                                                   std::vector<scene::MaterialEdits>         edits);

/// The materials `prop` is drawn with, in place of its model's; none: its model's own
const scene::MaterialSet* drawnMaterials(const Prop& prop);
/// The materials `prop` is drawn with: its drawn set's, else its model's; none without a model
std::span<const scene::Material> materialsOf(const Prop& prop);
/// What each of them is a surface of: its made set's, else its model's; none when nothing is known
std::span<const scene::SurfaceFacts> surfacesOf(const Prop& prop);
/// The images they read
std::span<const std::shared_ptr<const scene::Image>> imagesOf(const Prop& prop);
/// What the user changed of `prop`'s material `material`: empty when nothing
const scene::MaterialEdits& editsOf(const Prop& prop, uint32_t material);

}  // namespace fv::doc
