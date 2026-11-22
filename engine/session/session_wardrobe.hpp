#pragma once

#include "engine/doc/document.hpp"
#include "engine/io/scene_file.hpp"
#include "engine/scene/material_edits.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace fv::daz {
struct LoadedAsset;
}  // namespace fv::daz

namespace fv::session {

/// The vertex sets of `prop`'s worn items it doesn't draw (Prop::hiddenItems), in order: what flatten
/// leaves out (scene::FlattenOptions::hidden), and an export writes hidden
std::vector<uint32_t> hiddenSets(const doc::Prop& prop);
/// The lights of `prop`'s worn items it doesn't draw, in order: what flatten leaves dark
/// (scene::FlattenOptions::hiddenLights)
std::vector<uint32_t> hiddenLights(const doc::Prop& prop);

}  // namespace fv::session

/// What the session makes of what a DAZ figure wears for the rest of it (session_wardrobe.cpp)
namespace fv::session::detail {

/// What a scene file's figure `read` wears, as `loaded` put it on, into `prop`: the items the file has
/// hidden, hidden; those it couldn't put on (a product not installed here) kept to be saved back
void takeWorn(const io::SceneProp& read, const daz::LoadedAsset& loaded, doc::Prop& prop);

/// What `prop` wears, into `out` as a scene file keeps it (io::SceneProp::worn): each item put on from
/// the library with its key, number, label, whether it shows and its colour, and the file's it couldn't
/// put on kept; written where it changed since `saved` (the version as it was opened or saved)
void saveWorn(const doc::Prop& prop, const doc::Prop* saved, io::SceneProp& out);

/// `choices` and `edits` (one a material of the model before) for a figure's model whose materials were
/// each `materialWas` of it (daz::Redressed's): edits moved with their materials (none for one put on),
/// a shader on a material by its key now, a colour of an item taken off (`takenOff`) gone
/// @param before the model before's materials' keys (scene::materialKeys), `after` the model now's
void moveMaterials(scene::MaterialChoices&                  choices,
                   std::vector<scene::MaterialEdits>&       edits,
                   std::span<const std::optional<uint32_t>> materialWas,
                   std::span<const std::string>             before,
                   std::span<const std::string>             after,
                   std::span<const std::string>             takenOff);

}  // namespace fv::session::detail
